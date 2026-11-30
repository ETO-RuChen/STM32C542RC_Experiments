/**
 * @file dma_graph.c
 * @brief 在一个 LPDMA1_CH0 上构建 UART/TIM 混合节点图并支持运行时改链。
 *
 * 第一次读，从 dma_graph_build() 里的 N1～N6、A1～A2 看起，每一行对应一条日志或一段波形。
 * 再看 dma_graph_start()：CPU 只启动一次；最后看 dma_graph_request_mode()：按钮只改下一跳。
 * 正常环的一轮约 2.5 s（另有串口发送时间）；报警环是 4 组 75 ms 亮、75 ms 灭。
 * 这里是运行时切换 DMA 链表的测评，不是用 CPU 循环依次打印和调亮 LED。
 *
 * 本文件演示 STM32C5 LPDMA 链表最重要的使用方式之一：
 *
 *   - 一个 DMA 通道可以在不同节点中使用不同的硬件请求源；
 *   - 一个节点不仅保存源地址、目的地址和长度，也保存本节点的传输控制；
 *   - HAL_Q 负责在启动前把节点按顺序连接起来；
 *   - DMA 启动后，硬件沿着 CLLR 自动加载后继节点；
 *   - 运行中只修改 N6/A2 的完整 CLLR word，就能在两个闭环之间切换。
 *
 * 本例使用同一个 LPDMA1_CH0：
 *
 *   - PWM 节点：等待 TIM2 更新请求，把 SRAM 中的 32-bit 样本写入 TIM2->CCR1；
 *   - UART 节点：等待 USART2 TX 请求，把日志字节写入 USART2->TDR。
 *
 * 因为每个节点都带有自己的 CTR1/CTR2/CBR1/CSAR/CDAR/CLLR 镜像，
 * DMA 在节点边界会自动切换“等待谁的请求”和“如何搬运数据”。
 *
 * 节点只在启动前通过 HAL_Q 构建。运行后只在短临界区内更新 N6/A2
 * 描述符的完整 CLLR word；DMA 不停止、不重建。
 */
#include "dma_graph.h"
#include "app_main.h"
#include "app_config.h"
#include "pwm_waveform.h"
#include "mx_tim2.h"
#include "stm32c5xx_ll_tim.h"
#include "stm32c5xx_ll_usart.h"
#include <string.h>

volatile dma_graph_diagnostics_t g_dma_graph;

/*
 * 节点编号同时是 nodes[] 的数组下标。
 *
 * 这里故意把正常环和报警环放在同一个数组中：
 *   正常环：N1 -> N2 -> N3 -> N4 -> N5 -> N6 -> N1
 *   报警环：A1 -> A2 -> A1
 *
 * N6 和 A2 是两个“出口节点”。它们的 CLLR 后继地址不完全固定，
 * 会在 dma_graph_request_mode() 中被改成 N1 或 A1。
 */
enum { N1, N2, N3, N4, N5, N6, A1, A2, NODE_COUNT };

/*
 * hal_dma_node_t 不是普通的业务数据结构，而是 DMA 节点寄存器的内存镜像：
 *
 *   regs[0] = CTR1：地址递增方式、数据宽度、数据处理方式等
 *   regs[1] = CTR2：请求源、传输方向、触发方式等
 *   regs[2] = CBR1：本节点要传输的字节数
 *   regs[3] = CSAR：源地址
 *   regs[4] = CDAR：目的地址
 *   regs[5] = CLLR：下一节点地址及“哪些寄存器需要更新”的位
 *   info     = HAL 保存的节点格式信息
 *
 * _Alignas(4) 保证数组首地址满足 DMA 描述符的 32-bit 对齐要求。
 * 这些节点必须位于 DMA 可访问的 SRAM 中，不能放到只读 Flash。
 */
_Alignas(4) static hal_dma_node_t nodes[NODE_COUNT];

/* 两个 HAL_Q 对象只在构建阶段帮助我们组织节点；启动后 DMA 使用的是节点内存。 */
static hal_q_t normal_q;
static hal_q_t alarm_q;

/*
 * 指向 CubeMX2 生成的 TIM2 更新 DMA handle。
 *
 * mx_tim2.c 初始化 LPDMA1_CH0。UART 节点把请求源切到 USART2_TX，
 * 目的地址设为 USART2->TDR，同一通道即可完成两类搬运。
 */
static hal_dma_handle_t *graph_dma;

/*
 * N6 的“暗态保持”节点使用固定源地址。
 *
 * dark_zero 的值为 0，DMA 每次响应 TIM2 更新请求时都重复读取这个
 * SRAM word，写入 TIM2->CCR1，从而让 PWM 占空比一直为 0。源地址不递增，
 * 目的地址固定，传输次数由 N6 的 size_byte 决定。
 */
static uint32_t dark_zero;

/*
 * branch_words[mode] 是一个完整的 CLLR 值：
 *
 *   高位的 LL_DMA_UPDATE_ALL：
 *       告诉 DMA 加载后继节点的 CTR1/CTR2/CBR1/CSAR/CDAR/CLLR；
 *
 *   低位的 DMA_CLLR_LA：
 *       保存后继节点在 CLBAR 基地址窗口内的地址偏移。
 *
 * 这里不保存绝对地址，是因为 STM32C5 的 CLLR 地址字段与 CLBAR
 * 配合使用。所有节点必须落在同一个 64 KB link-address window。
 */
static uint32_t branch_words[2];

/* 只有启动成功后才允许接受按键的运行时改链请求。 */
static bool graph_started;

/*
 * 对静态线性寻址节点，HAL/LL 规定 CLLR 位于 regs[5]。
 * 如果未来升级 HAL 后节点布局改变，这个编译期断言会提醒维护者复核
 * 下面所有直接访问 regs[LL_DMA_NODE_CLLR_REG_OFFSET] 的代码。
 */
_Static_assert(LL_DMA_NODE_CLLR_REG_OFFSET == 5U, "Recheck static node format");

/**
 * @brief 在 HAL 处理 DMA 中断之前，将本通道的首个硬件错误现场保存到 g_dma_graph。
 * @param[in] hdma 产生本次中断的 DMA 句柄，由中断包装函数传入。
 * @note 只记录传输、取链或配置错误；其他通道、无错误和重复错误均不覆盖快照。
 */
void dma_graph_capture_error(hal_dma_handle_t *hdma)
{
  /*
   * HAL DMA 错误处理的时序很重要：
   *
   *   1. DMA 产生 DTE/ULE/USE 错误并进入 IRQ；
   *   2. app_diagnostics.c 的 --wrap 入口先调用本函数；
   *   3. 本函数保存硬件寄存器；
   *   4. 才进入真实 HAL_DMA_IRQHandler()，由 HAL 清除错误并回调 graph_error()。
   *
   * 只记录第一个错误的好处是：后续 HAL 清理、连锁错误或重复 IRQ 不会
   * 覆盖最接近根因的现场。
   */
  DMA_Channel_TypeDef *channel = HAL_DMA_GetLLInstance(hdma);
  if ((hdma != graph_dma) || (g_dma_graph.error_snapshot_valid != 0U)
      || ((channel->CSR & (DMA_CSR_DTEF | DMA_CSR_ULEF | DMA_CSR_USEF)) == 0U))
  {
    return;
  }

  /* 保存错误发生瞬间的当前通道状态，便于判断是数据搬运还是链表更新失败。 */
  g_dma_graph.error_csr = channel->CSR;
  g_dma_graph.error_ccr = channel->CCR;
  g_dma_graph.error_cbr1 = channel->CBR1;
  g_dma_graph.error_ctr1 = channel->CTR1;
  g_dma_graph.error_ctr2 = channel->CTR2;
  g_dma_graph.error_cllr = channel->CLLR;
  g_dma_graph.error_src = channel->CSAR;
  g_dma_graph.error_dest = channel->CDAR;
  g_dma_graph.error_snapshot_valid = 1U;
}

/**
 * @brief 处理链表运行错误：累计一次错误，记录 HAL 错误码，并停在故障现场。
 * @param[in] hdma HAL 报告错误的 DMA 通道句柄，用于读取错误码。
 * @note 这是注册给 HAL 的错误回调；进入 app_fault() 后不会返回。
 */
static void graph_error(hal_dma_handle_t *hdma)
{
  /*
   * 这是 HAL 注册的 DMA 错误回调。
   * 寄存器现场已经在 app_diagnostics.c 的 --wrap IRQ 入口中保存，
   * 这里负责记录 HAL 错误位图并进入统一故障停机流程。
   */
  ++g_dma_graph.error_count;
  g_dma_graph.error_codes = HAL_DMA_GetLastErrorCodes(hdma);
  app_fault(APP_FAULT_DMA_RUNTIME, g_dma_graph.error_codes);
}

typedef enum { UART_LOG, PWM_SAMPLES, DARK_HOLD } node_kind_t;

/**
 * @brief 把一次 UART 发送或一段 PWM 输出编码为 DMA 描述符，写入 nodes[index]。
 * @param[in] index 目标节点的数组下标（N1～N6 或 A1～A2）。
 * @param[in] kind 节点种类，决定外设请求、传输宽度以及源地址是否递增。
 * @param[in] data DMA 要读取的源地址；只保存地址，不复制数据，运行期间必须保持有效。
 * @param[in] size 传输总字节数（1～65535），不是样本个数。PWM 节点按 4 字节传输。
 * @note 此时只填写描述符，不启动外设；节点参数或 HAL 构建失败时进入故障处理。
 */
static void build_node(uint32_t index, node_kind_t kind, const void *data, uint32_t size)
{
  /*
   * 填写一个完整的静态线性寻址节点。
   *
   * “静态”在这里的含义不是数据永远不能变，而是节点内的寄存器字段
   * 在 HAL_Q 构建完成后不会由 HAL 再压缩或重新格式化。运行期间 DMA
   * 直接从 nodes[] 读取这些寄存器镜像。
   *
   * 每个节点都带完整传输配置，因此同一通道能在节点边界切换 UART/TIM
   * request、地址宽度、传输长度和源地址递增方式。
   */
  hal_dma_node_config_t config = {0};
  const bool timer = kind != UART_LOG;
  const uint32_t source = (uint32_t)data;
  const uint32_t destination = timer ? (uint32_t)&TIM2->CCR1 : (uint32_t)&USART2->TDR;

  /*
   * request 是“谁来请求 DMA 搬运”的选择：
   *   - timer=true  ：TIM2 更新事件，每 1 ms 消费一个 PWM 样本；
   *   - timer=false ：USART2 TX 请求，发送一个日志字节。
   *
   * LPDMA1_CH0 可以使用 USART2_TX 请求，因此不需要 CPU 介入 UART 节点。
   */
  config.xfer.request = timer ? HAL_LPDMA1_REQUEST_TIM2_UPD : HAL_LPDMA1_REQUEST_USART2_TX;

  /* 本例所有数据方向都是 memory -> peripheral。 */
  config.xfer.direction = HAL_DMA_DIRECTION_MEMORY_TO_PERIPH;

  /*
   * PWM 暗态保持需要反复读取同一个 0；普通 PWM/日志则顺序读取数组或字符串。
   * 因此只有 DARK_HOLD 节点才关闭源地址递增。
   */
  config.xfer.src_inc = kind == DARK_HOLD ? HAL_DMA_SRC_ADDR_FIXED : HAL_DMA_SRC_ADDR_INCREMENTED;

  /*
   * 外设数据寄存器地址必须固定：
   *   - USART2->TDR 每个字节都写同一个地址；
   *   - TIM2->CCR1 每个 32-bit 样本也都写同一个地址。
   */
  config.xfer.dest_inc = HAL_DMA_DEST_ADDR_FIXED;

  /*
   * USART2 是按字节发送；TIM2->CCR1 是 32-bit 寄存器。
   * 源和目的宽度都匹配各自外设寄存器的使用方式。
   */
  config.xfer.src_data_width = timer ? HAL_DMA_SRC_DATA_WIDTH_WORD : HAL_DMA_SRC_DATA_WIDTH_BYTE;
  config.xfer.dest_data_width = timer ? HAL_DMA_DEST_DATA_WIDTH_WORD : HAL_DMA_DEST_DATA_WIDTH_BYTE;

  /*
   * 请求模式、流控和事件模式：
   *   - BURST：按照 LPDMA 的硬件请求突发规则处理；
   *   - DMA：由 DMA 自己作为流控方；
   *   - EVENT_Q：以整个队列为事件粒度，而不是每个节点都产生一次完成事件。
   *
   * 本例采用 HAL_DMA_StartLinkedListXfer() 的 silent 启动方式，正常传输
   * 不依赖完成中断；错误中断仍会单独打开。
   */
  config.hw_request_mode = HAL_DMA_HARDWARE_REQUEST_BURST;
  config.flow_ctrl_mode = HAL_DMA_FLOW_CONTROL_DMA;
  config.xfer_event_mode = HAL_DMA_LINKEDLIST_XFER_EVENT_Q;

  /*
   * 触发器在本例中被屏蔽，真正的搬运节拍来自上面的硬件 request。
   * 保留统一配置是为了让节点格式完整、明确，并与 STM32 HAL 的节点模型一致。
   */
  config.trigger.source = HAL_LPDMA1_TRIGGER_EXTI0;
  config.trigger.polarity = HAL_DMA_TRIGGER_POLARITY_MASKED;
  config.trigger.mode = HAL_DMA_TRIGGER_SINGLE_BURST_TRANSFER;

  /* 目标数据处理使用 HAL 定义的默认补齐/截断规则。 */
  config.data_handling.trunc_padd = HAL_DMA_DEST_DATA_TRUNC_LEFT_PADD_ZERO;

  /* 把业务层传入的地址和字节数放入节点配置。 */
  config.src_addr = source;
  config.dest_addr = destination;
  config.size_byte = size;

  /*
   * 这些检查尽量在构图阶段暴露错误：
   *   - 节点下标不能越界；
   *   - DMA block size 不能为 0，也不能超过 CBR1 可表达的范围；
   *   - 32-bit TIM2 节点的源、目的地址和长度必须 4 字节对齐。
   *
   * UART 节点允许按字节工作，所以不要求 timer=false 时的 4 字节对齐。
   */
  if ((index >= NODE_COUNT) || (size == 0U) || (size > 65535U)
      || (timer && (((source | destination | size) & 3U) != 0U)))
  {
    app_fault(APP_FAULT_NODE_BUILD, index);
  }

  /*
   * HAL_DMA_FillNodeConfig() 会把上面的抽象 HAL 配置编码成 DMA 节点的
   * CTR1/CTR2/CBR1/CSAR/CDAR/CLLR 六个寄存器字段。
   *
   * 这里选择 HAL_DMA_NODE_LINEAR_ADDRESSING，表示 CLLR 中的后继地址
   * 使用“相对于 CLBAR 的线性地址偏移”格式。
   */
  app_check_status(HAL_DMA_FillNodeConfig(&nodes[index], &config,
                    HAL_DMA_NODE_LINEAR_ADDRESSING), APP_FAULT_NODE_BUILD);
}

/**
 * @brief 建立一个 UART 节点，让 DMA 将一条日志逐字节送到 USART2。
 * @param[in] index 用来存放该描述符的节点下标。
 * @param[in] text 以 NUL 结尾、在 DMA 运行期间保持有效的日志；末尾的 NUL 不发送。
 */
static void uart_node(uint32_t index, const char *text)
{
  /*
   * 一个 uart_node 对应一条完整日志。
   * 节点直接使用 Flash 中字符串的起始地址和精确字节数；
   * 长度不包含字符串末尾的 NUL，因为 NUL 不应发送到串口。
   */
  build_node(index, UART_LOG, text, strlen(text));
}

/**
 * @brief 将一段已填写的节点按下标顺序连接起来，并让末节点指回首节点。
 * @param[out] queue 用于接收初始化结果和环形链接信息的 HAL 队列对象。
 * @param[in] first 首节点下标，包含在环内。
 * @param[in] last 尾节点下标，包含在环内，不能小于 first。
 * @pre 在 DMA 启动前调用；指定范围内的节点必须已经构建好。
 */
static void build_ring(hal_q_t *queue, uint32_t first, uint32_t last)
{
  app_check_status(HAL_Q_Init(queue, &HAL_DMA_LinearAddressing_DescOps), APP_FAULT_QUEUE_BUILD);
  for (uint32_t index = first; index <= last; ++index)
  {
    app_check_status(HAL_Q_InsertNode_Tail(queue, &nodes[index]), APP_FAULT_QUEUE_BUILD);
  }
  app_check_status(HAL_Q_SetCircularLinkQ_Head(queue), APP_FAULT_QUEUE_BUILD);
}

/**
 * @brief 准备波形表，构建正常、报警两组共八个节点，并预先算好两个模式的出口链接。
 * @pre mx_system_init() 已成功，并已将 TIM2 更新请求绑定到 DMA 通道。
 * @note 由 app_run() 在启动时调用一次；本函数只建链，不产生 PWM 或串口输出。
 */
void dma_graph_build(void)
{
  /*
   * 1. 检查节点数组的物理位置。
   *
   * CLLR 的 LA 字段只保存节点地址的低地址部分，高 16 位由 DMA 的
   * CLBAR（Linked-list Base Address Register）提供。因此所有节点必须：
   *   - 4 字节对齐；
   *   - 位于 DMA 可以读取的 SRAM1；
   *   - 完整落在本例允许的 SRAM1 范围内；
   *   - 首地址和末地址具有相同的 CLBAR 高 16 位，也就是同一个 64 KB 窗口。
   *
   * 如果数组跨越窗口，DMA 根据“CLBAR + CLLR.LA”重建出的地址就会错误。
   */
  const uint32_t first = (uint32_t)&nodes[0];
  const uint32_t last = first + sizeof(nodes) - 1U;
  if (((first & 3U) != 0U) || (first < SRAM1_BASE) || (last >= 0x20010000U)
      || ((first & DMA_CLBAR_LBA) != (last & DMA_CLBAR_LBA)))
  {
    app_fault(APP_FAULT_NODE_MEMORY, first);
  }
  g_dma_graph.first_address = first;
  g_dma_graph.last_address = last;

  /*
   * 2. 生成 PWM 查找表。
   *
   * 这些表由 pwm_waveform.c 放在可被 DMA 访问的 SRAM 中：
   *   - fade_up    ：从 0 渐变到最大占空比；
   *   - fade_down  ：从最大占空比渐变回 0；
   *   - alarm_flash：亮灭交替的报警波形。
   */
  if (!pwm_waveform_init()) { app_fault(APP_FAULT_WAVEFORM, 0U); }

  /*
   * 3. CubeMX2 已将 TIM2 Update 绑定到高优先级循环 DMA 通道。
   * 启动时传入 normal_q，由 DMA 从 N1 开始执行应用节点。
   */
  graph_dma = mx_tim2_gethandle()->hdma[HAL_TIM_DMA_ID_UPD];

  /* 4. 发生 DTE/ULE/USE 时由 graph_error() 统一处理。 */
  app_check_status(HAL_DMA_RegisterXferErrorCallback(graph_dma, graph_error), APP_FAULT_DMA_CONFIG);

  /*
   * 5. 创建正常环的六个节点。
   *
   * 节点的业务含义：
   *   N1：发送正常模式开始日志；
   *   N2：执行 1 秒渐亮；
   *   N3：发送 LED 达到最大亮度日志；
   *   N4：执行 1 秒渐暗；
   *   N5：发送正常模式周期结束日志；
   *   N6：写入 0 占空比，保持全暗 500 ms。
   */
  /* 每个 PWM 节点对应一段连续的查找表。TIM2 每产生一次 update request，
   * DMA 就取出一个 32-bit CCR1 样本，故一个样本对应一个 PWM 周期。 */
  uart_node(N1, "[NORMAL] Cycle Start\r\n");
  build_node(N2, PWM_SAMPLES, fade_up, sizeof(fade_up));
  uart_node(N3, "[NORMAL] LED Max\r\n");
  build_node(N4, PWM_SAMPLES, fade_down, sizeof(fade_down));
  uart_node(N5, "[NORMAL] Cycle Done\r\n");
  build_node(N6, DARK_HOLD, &dark_zero,
             APP_DARK_HOLD_MS * APP_PWM_FREQUENCY_HZ / 1000U * sizeof(dark_zero));

  /*
   * 6. 用 HAL_Q 按 N1 -> N2 -> ... -> N6 的顺序插入节点。
   *
   * HAL_Q 并不是另一个 DMA 通道；它只是一个“构建器”，会修改每个
   * hal_dma_node_t 的 CLLR 字段，使前一个节点指向后一个节点。
   */
  /*
   * 把正常队列的尾节点 N6 指回头节点 N1，形成闭环。
   * SetCircularLinkQ_Head() 同时设置 normal_q.p_first_circular_node，
   * 让 HAL_DMA_StartLinkedListXfer() 知道这是循环链表。
   */
  build_ring(&normal_q, N1, N6);
  g_dma_graph.node_count = normal_q.node_nbr;

  /*
   * 7. 创建报警环：
   *   A1：发送报警日志；
   *   A2：执行 4 次亮/灭闪烁。
   */
  uart_node(A1, "[ALARM] Active\r\n");
  build_node(A2, PWM_SAMPLES, alarm_flash, sizeof(alarm_flash));

  /* 把 A2 指回 A1，使报警环本身可以独立循环。 */
  build_ring(&alarm_q, A1, A2);
  g_dma_graph.node_count += alarm_q.node_nbr;

  /*
   * 8. 预先生成两个“分支出口”的完整 CLLR word。
   *
   * 对线性寻址节点，CLLR.LA 保存的是：
   *
   *       后继节点地址 & DMA_CLLR_LA
   *
   * 而 CLBAR 高地址部分由 DMA 通道提供。因为 N1 和 A1 与所有节点
   * 在同一个窗口内，写入这个偏移就足够定位后继节点。
   *
   * LL_DMA_UPDATE_ALL 很关键：它要求 DMA 在跳转时把后继节点的全部
   * 配置寄存器一起加载，而不是只更新地址字段。这样从 N6 跳到 A1
   * 时，DMA 会自动从 PWM 配置切换到 UART 配置；从 A2 跳到 N1 时
   * 也会执行反向切换。
   */
  branch_words[APP_MODE_NORMAL] = LL_DMA_UPDATE_ALL | ((uint32_t)&nodes[N1] & DMA_CLLR_LA);
  branch_words[APP_MODE_ALARM] = LL_DMA_UPDATE_ALL | ((uint32_t)&nodes[A1] & DMA_CLLR_LA);

  /*
   * 默认从正常环开始，因此先把 A2 的出口设置为 N1。
   * N6 -> N1 是 normal_q 构建时已经设置好的；A2 -> N1 使之后从报警
   * 环切回正常环时也有一个安全、完整的目标。
   */
  nodes[A2].regs[LL_DMA_NODE_CLLR_REG_OFFSET] = branch_words[APP_MODE_NORMAL];
}

/**
 * @brief 从正常环的 N1 启动单通道 DMA，打开 USART2 发送请求和 TIM2 PWM 输出。
 * @pre dma_graph_build() 已完成，SysTick 尚未暂停，以便等待发送器就绪时检查超时。
 * @note 启动成功后节点由硬件自行执行；未能启动时进入故障处理。
 */
void dma_graph_start(void)
{
  /*
   * 从这一刻开始，graph_dma 独占这些数据通路：
   *   - 不要再调用 HAL_UART_Transmit_DMA()；
   *   - 不要再调用普通的 HAL_TIM DMA 启动接口；
   *   - 不要在 CPU 中逐次写 CCR1 或手动发送节点数据。
   *
   * 否则会和链表对同一外设/请求源的控制发生冲突。
   */

  /*
   * 1. 先让 USART2 进入可发送状态。
   *
   * DMA 只负责把字节写入 TDR，USART 本身仍必须开启，并且要等发送器
   * acknowledge（TEACK）就绪。等到这里完成后，再打开 UART TX DMA 请求，
   * 可以避免链表刚启动时遇到一个尚未准备好的外设。
   */
  LL_USART_Enable(USART2);
  uint32_t wait_start = HAL_GetTick();
  while (LL_USART_IsActiveFlag_TEACK(USART2) == 0U)
  {
    if (HAL_GetTick() - wait_start > APP_UART_TIMEOUT_MS)
    {
      app_fault(APP_FAULT_UART_TX, USART2->ISR);
    }
  }
  LL_USART_EnableDMAReq_TX(USART2);

  /*
   * 2. 在启动 DMA 前完成内存屏障。
   *
   * __DMB() 保证 CPU 对 nodes[]、队列和 branch_words 的内存访问顺序
   * 在启动 DMA 前已经对系统内存观察者可见，避免 DMA 看到“通道已启用
   * 但描述符还没写完”的顺序问题。
   */
  __DMB();

  /*
   * 3. 从 normal_q 的头节点 N1 启动链表。
   *
   * 该 API 使用 silent 模式启动：正常的完成事件不要求 CPU 逐节点处理；
   * 但下面仍显式打开 DTE/ULE/USE 三类错误中断，便于发现链表或数据错误。
   */
  app_check_status(HAL_DMA_StartLinkedListXfer(graph_dma, &normal_q), APP_FAULT_DMA_START);

  /* DTE=data transfer error，ULE=update linked-list error，USE=user setting error。 */
  LL_DMA_EnableIT_DTE(LPDMA1_CH0);
  LL_DMA_EnableIT_ULE(LPDMA1_CH0);
  LL_DMA_EnableIT_USE(LPDMA1_CH0);

  ++g_dma_graph.starts;

  /*
   * 4. 打开 TIM2 Update DMA request。
   *
   * 必须在 DMA 已经准备好之后再打开，避免 TIM2 提前产生 update request
   * 而 DMA 尚未完成当前节点指针的初始化。
   */
  LL_TIM_EnableDMAReq_UPDATE(TIM2);

  /* 启动 TIM2 PWM 输出；之后每次 update request 会消费一个 PWM 样本。 */
  hal_tim_handle_t *timer = mx_tim2_gethandle();
  app_check_status(HAL_TIM_OC_StartChannel(timer, HAL_TIM_CHANNEL_1), APP_FAULT_PWM_START);
  app_check_status(HAL_TIM_Start(timer), APP_FAULT_PWM_START);

  /* 到这里才允许按键回调请求运行时改链。 */
  graph_started = true;
}

/**
 * @brief 在 DMA 不停机的情况下改写两个出口节点，让链表转入指定模式。
 * @param[in] mode 目标模式：APP_MODE_NORMAL（呼吸）或 APP_MODE_ALARM（闪烁）。
 * @retval true 两个后继链接均已写入；当前节点可能尚未结束，灯效不一定立即改变。
 * @retval false DMA 图尚未启动或模式无效；记录一次拒绝，不改节点。
 */
bool dma_graph_request_mode(app_mode_t mode)
{
  /*
   * 改链只能发生在 DMA 已经完成启动之后，且 mode 必须是合法枚举值。
   * 失败时不碰任何节点，调用者可以把它当作“请求未提交”处理。
   */
  if (!graph_started || ((mode != APP_MODE_NORMAL) && (mode != APP_MODE_ALARM)))
  {
    ++g_dma_graph.rejected_relinks;
    return false;
  }

  /*
   * 运行时改链的关键不在于“同时写两个寄存器”，而在于写入顺序。
   *
   * 假设当前在正常环，想切到报警环：
   *
   *   1. 先把 A2 -> A1，确保报警环已经闭合；
   *   2. 再把 N6 -> A1，把正常环的出口接到报警环入口。
   *
   * 假设当前在报警环，想切回正常环：
   *
   *   1. 先把 N6 -> N1，确保正常环已经闭合；
   *   2. 再把 A2 -> N1，把报警环的出口接到正常环入口。
   *
   * 这样即使 DMA 正好在两个写操作之间读取了其中一个出口，也只会
   * 进入一个已经闭合的环，最终一定会收敛到目标模式。
   */
  uint32_t primask = __get_PRIMASK();

  /*
   * EXTI 按键回调和 DMA 错误 IRQ 都可能访问相关状态。
   * 临界区保证两个 CLLR word 不会被其它中断在中间插入操作。
   * 原来的 PRIMASK 会在函数结束时恢复，而不是无条件开启中断。
   */
  __disable_irq();

  /*
   * 对静态线性节点，CLLR 位于 regs[5]。
   * volatile 同时表达两个意图：
   *   - 编译器不能把写操作优化掉或合并掉；
   *   - 这些内存可能被 DMA 硬件异步读取。
   */
  volatile uint32_t *normal_link = &nodes[N6].regs[LL_DMA_NODE_CLLR_REG_OFFSET];
  volatile uint32_t *alarm_link = &nodes[A2].regs[LL_DMA_NODE_CLLR_REG_OFFSET];
  uint32_t word = branch_words[mode];

  if (mode == APP_MODE_ALARM)
  {
    /* 先闭合报警环 A2 -> A1，再打开正常环出口 N6 -> A1。 */
    *alarm_link = word;
    __DMB();
    *normal_link = word;
  }
  else
  {
    /* 先闭合正常环 N6 -> N1，再打开报警环出口 A2 -> N1。 */
    *normal_link = word;
    __DMB();
    *alarm_link = word;
  }

  /*
   * __DMB() 保证两个内存写入的顺序对 DMA 可见；
   * __DSB() 进一步等待这些显式内存访问完成，再恢复中断。
   * 屏障不会撤回 DMA 已经取走的旧链接。按键后以串口出现新模式的第一条日志为准，
   * 不要把 relinks 增加的时刻当作 PWM 已经切换，也不应为切换再启动一次 DMA。
   */
  __DSB();
  ++g_dma_graph.relinks;
  __set_PRIMASK(primask);
  return true;
}
