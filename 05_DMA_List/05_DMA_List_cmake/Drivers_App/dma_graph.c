/**
 * @file dma_graph.c
 * @brief 在一个 LPDMA1_CH0 上构建 UART/TIM 混合节点图并支持运行时改链。
 *
 * 第一次读，从 dma_graph_build() 里的 N1～N6、A1～A2 看起，每一行对应一条日志或一段波形。
 * 再看 dma_graph_start()：CPU 只启动一次；最后看 dma_graph_request_mode()：按钮只改下一跳。
 * 正常环的一轮约 2.5 s（另有串口发送时间）；报警环是 4 组 75 ms 亮、75 ms 灭。
 * 这里是运行时切换 DMA 链表的测评，不是用 CPU 循环依次打印和调亮 LED。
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

/* nodes[] 存的是“如何搬运”的描述符，不是要发送的字节或 LED 的亮度值。
 * N1～N6 和 A1～A2 按各自的执行顺序编号；每个尾节点的 CLLR 决定接下来进哪个环。 */
enum { N1, N2, N3, N4, N5, N6, A1, A2, NODE_COUNT };
_Alignas(4) static hal_dma_node_t nodes[NODE_COUNT];
static hal_q_t normal_q;
static hal_q_t alarm_q;
static hal_dma_handle_t *graph_dma;
/* N6 要输出 500 个零，但无需存 500 个零：让 DMA 每次都读同一个 SRAM 字。 */
static uint32_t dark_zero;
static uint32_t branch_words[2];
static bool graph_started;

_Static_assert(LL_DMA_NODE_CLLR_REG_OFFSET == 5U, "Recheck static node format");

/**
 * @brief 在 HAL 处理 DMA 中断之前，将本通道的首个硬件错误现场保存到 g_dma_graph。
 * @param[in] hdma 产生本次中断的 DMA 句柄，由中断包装函数传入。
 * @note 只记录传输、取链或配置错误；其他通道、无错误和重复错误均不覆盖快照。
 */
void dma_graph_capture_error(hal_dma_handle_t *hdma)
{
  /* 链接器的 IRQ 包装函数先到这里，再交给 HAL。只保存本通道的第一个硬件错误：
   * CSR 看出错类型，CBR1 看剩余字节，CSAR/CDAR 看源和目的地址，CLLR 看当时的后继链接。
   * HAL 处理错误后这些寄存器可能已改变，所以故障回调里再读就晚了。 */
  DMA_Channel_TypeDef *channel = HAL_DMA_GetLLInstance(hdma);
  if ((hdma != graph_dma) || (g_dma_graph.error_snapshot_valid != 0U)
      || ((channel->CSR & (DMA_CSR_DTEF | DMA_CSR_ULEF | DMA_CSR_USEF)) == 0U))
  {
    return;
  }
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
  /* 第二步才拿 HAL 解码的错误位，并停机；与上面的原始寄存器现场配套观察。 */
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
  /* 看一个节点只问三件事：谁催它搬、从哪里读、写到哪里。
   * UART_LOG：USART2 能接收下一个发送字节时，从文本取 1 字节，写 TDR。
   * PWM_SAMPLES：TIM2 更新时，从查找表取 1 个 32 位比较值，写 CCR1，决定 PWM 脉宽。
   * DARK_HOLD：外设、宽度和节拍与 PWM 相同，但源地址不走动，始终读零。 */
  hal_dma_node_config_t config = {0};
  const bool timer = kind != UART_LOG;
  const uint32_t source = (uint32_t)data;
  const uint32_t destination = timer ? (uint32_t)&TIM2->CCR1 : (uint32_t)&USART2->TDR;
  config.xfer.request = timer ? HAL_LPDMA1_REQUEST_TIM2_UPD : HAL_LPDMA1_REQUEST_USART2_TX;
  config.xfer.direction = HAL_DMA_DIRECTION_MEMORY_TO_PERIPH;
  config.xfer.src_inc = kind == DARK_HOLD ? HAL_DMA_SRC_ADDR_FIXED : HAL_DMA_SRC_ADDR_INCREMENTED;
  config.xfer.dest_inc = HAL_DMA_DEST_ADDR_FIXED;
  config.xfer.src_data_width = timer ? HAL_DMA_SRC_DATA_WIDTH_WORD : HAL_DMA_SRC_DATA_WIDTH_BYTE;
  config.xfer.dest_data_width = timer ? HAL_DMA_DEST_DATA_WIDTH_WORD : HAL_DMA_DEST_DATA_WIDTH_BYTE;
  config.xfer.priority = HAL_DMA_PRIORITY_HIGH;
  config.hw_request_mode = HAL_DMA_HARDWARE_REQUEST_BURST;
  config.flow_ctrl_mode = HAL_DMA_FLOW_CONTROL_DMA;
  config.xfer_event_mode = HAL_DMA_LINKEDLIST_XFER_EVENT_Q;
  /* trigger 被 MASKED：这里的 EXTI0 不参与搬运。实际节拍来自上面的 UART/TIM 请求；
   * 板上按钮走另外的 EXTI13，只负责改链。 */
  config.trigger.source = HAL_LPDMA1_TRIGGER_EXTI0;
  config.trigger.polarity = HAL_DMA_TRIGGER_POLARITY_MASKED;
  config.trigger.mode = HAL_DMA_TRIGGER_SINGLE_BURST_TRANSFER;
  config.data_handling.trunc_padd = HAL_DMA_DEST_DATA_TRUNC_LEFT_PADD_ZERO;
  config.src_addr = source;
  config.dest_addr = destination;
  config.size_byte = size;
  /* HAL 要的是字节数，不是样本数。一个 PWM 样本占 4 字节，所以地址与长度都要按字对齐。 */
  if ((index >= NODE_COUNT) || (size == 0U) || (size > 65535U)
      || (timer && (((source | destination | size) & 3U) != 0U)))
  {
    app_fault(APP_FAULT_NODE_BUILD, index);
  }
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
  /* strlen 包含文字里的 CR/LF，不包含末尾的 NUL。文本在 Flash 中，不用 CPU 逐字节发。 */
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
  /* HAL_Q 在启动前把描述符依次相连，最后让尾节点指回队首。运行时沿链接走的是 DMA，不是 CPU。 */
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
  /* 后继地址不是单独存一个完整指针：CLBAR 给出高 16 位，CLLR.LA 提供位 [15:2]；
   * 最低两位因 4 字节对齐而为零。整个描述符数组必须在同一个 64 KB SRAM 窗口内。 */
  const uint32_t first = (uint32_t)&nodes[0];
  const uint32_t last = first + sizeof(nodes) - 1U;
  if (((first & 3U) != 0U) || (first < SRAM1_BASE) || (last >= 0x20010000U)
      || ((first & DMA_CLBAR_LBA) != (last & DMA_CLBAR_LBA)))
  {
    app_fault(APP_FAULT_NODE_MEMORY, first);
  }
  g_dma_graph.first_address = first;
  g_dma_graph.last_address = last;
  if (!pwm_waveform_init()) { app_fault(APP_FAULT_WAVEFORM, 0U); }

  /* 借用生成代码已绑定给 TIM2 更新的 LPDMA1_CH0，不启用 USART2 的另一条 DMA 通道。
   * 两种外设都由这一条通道服务，节点决定此刻响应哪一个请求。 */
  graph_dma = mx_tim2_gethandle()->hdma[HAL_TIM_DMA_ID_UPD];
  hal_dma_linkedlist_xfer_config_t config =
  {
    .priority = HAL_DMA_PRIORITY_HIGH,
    .xfer_event_mode = HAL_DMA_LINKEDLIST_XFER_EVENT_Q
  };
  app_check_status(HAL_DMA_SetConfigLinkedListXfer(graph_dma, &config), APP_FAULT_DMA_CONFIG);
  app_check_status(HAL_DMA_SetLinkedListXferExecutionMode(graph_dma, HAL_DMA_LINKEDLIST_EXECUTION_Q),
                    APP_FAULT_DMA_CONFIG);
  app_check_status(HAL_DMA_RegisterXferErrorCallback(graph_dma, graph_error), APP_FAULT_DMA_CONFIG);

  /* 正常环：开始日志 → 渐亮 1 s → 峰值日志 → 渐暗 1 s → 结束日志 → 全暗 0.5 s。
   * 比如看见 LED Max 是 N3 已经开始发串口；它前面的 N2 已把渐亮表搬完。 */
  uart_node(N1, "[NORMAL] Cycle Start\r\n");
  build_node(N2, PWM_SAMPLES, fade_up, sizeof(fade_up));
  uart_node(N3, "[NORMAL] LED Max\r\n");
  build_node(N4, PWM_SAMPLES, fade_down, sizeof(fade_down));
  uart_node(N5, "[NORMAL] Cycle Done\r\n");
  build_node(N6, DARK_HOLD, &dark_zero,
             APP_DARK_HOLD_MS * APP_PWM_FREQUENCY_HZ / 1000U * sizeof(dark_zero));
  build_ring(&normal_q, N1, N6);
  g_dma_graph.node_count = normal_q.node_nbr;

  /* 报警环只有两步：A1 发日志，A2 消耗 600 个 1 ms 样本完成四组亮灭。 */
  uart_node(A1, "[ALARM] Active\r\n");
  build_node(A2, PWM_SAMPLES, alarm_flash, sizeof(alarm_flash));
  build_ring(&alarm_q, A1, A2);
  g_dma_graph.node_count += alarm_q.node_nbr;

  /* 每种模式预先算好一个完整链接字：下一节点的位置 + 需要重载的寄存器位。
   * 上电时 N6 已经回到 N1，这里也让 A2 指向 N1。按键请求报警时才会把两者都指向 A1。 */
  branch_words[APP_MODE_NORMAL] = LL_DMA_UPDATE_ALL | ((uint32_t)&nodes[N1] & DMA_CLLR_LA);
  branch_words[APP_MODE_ALARM] = LL_DMA_UPDATE_ALL | ((uint32_t)&nodes[A1] & DMA_CLLR_LA);
  nodes[A2].regs[LL_DMA_NODE_CLLR_REG_OFFSET] = branch_words[APP_MODE_NORMAL];
}

/**
 * @brief 从正常环的 N1 启动单通道 DMA，打开 USART2 发送请求和 TIM2 PWM 输出。
 * @pre dma_graph_build() 已完成，SysTick 尚未暂停，以便等待发送器就绪时检查超时。
 * @note 启动成功后节点由硬件自行执行；未能启动时进入故障处理。
 */
void dma_graph_start(void)
{
  /* 首节点 N1 就要写串口。先等 USART2 发送器就绪（TEACK）并允许它发 DMA 请求，
   * 后面由链表写 TDR；不要再并行调用 HAL_UART_Transmit_DMA 抢同一个发送端。 */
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

  /* 先写好 RAM 中的节点，再启动 DMA。普通节点完成不通知 CPU，只打开数据传输错误、
   * 链表更新错误和用户配置错误三种中断，正常运行不用“中断接力”。 */
  __DMB();
  app_check_status(HAL_DMA_StartLinkedListXfer(graph_dma, &normal_q), APP_FAULT_DMA_START);
  LL_DMA_EnableIT_DTE(LPDMA1_CH0);
  LL_DMA_EnableIT_ULE(LPDMA1_CH0);
  LL_DMA_EnableIT_USE(LPDMA1_CH0);
  HAL_CORTEX_NVIC_DisableIRQ(LPDMA2_CH0_IRQn);
  HAL_CORTEX_NVIC_DisableIRQ(USART2_IRQn);
  HAL_CORTEX_NVIC_DisableIRQ(TIM2_IRQn);
  ++g_dma_graph.starts;
  /* 通道就绪后，再打开 TIM2 更新请求、打开 PA5 对应的输出通道并启动计数器。 */
  LL_TIM_EnableDMAReq_UPDATE(TIM2);
  hal_tim_handle_t *timer = mx_tim2_gethandle();
  app_check_status(HAL_TIM_OC_StartChannel(timer, HAL_TIM_CHANNEL_1), APP_FAULT_PWM_START);
  app_check_status(HAL_TIM_Start(timer), APP_FAULT_PWM_START);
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
  if (!graph_started || ((mode != APP_MODE_NORMAL) && (mode != APP_MODE_ALARM)))
  {
    ++g_dma_graph.rejected_relinks;
    return false;
  }

  /* 改的是 SRAM 中 N6/A2 的下一跳，不是把正在执行的节点强行打断。
   * 去报警：先 A2→A1（目标能自循环），再 N6→A1（原环出口接过去）；
   * 回正常：先 N6→N1，再 A2→N1。两个写入之间的 DMB 保证写入顺序。
   * 临时关 CPU 中断不等于暂停 DMA：若旧链接已被取走，可能要等下次经过出口才切换。 */
  uint32_t primask = __get_PRIMASK();
  __disable_irq();
  volatile uint32_t *normal_link = &nodes[N6].regs[LL_DMA_NODE_CLLR_REG_OFFSET];
  volatile uint32_t *alarm_link = &nodes[A2].regs[LL_DMA_NODE_CLLR_REG_OFFSET];
  uint32_t word = branch_words[mode];
  if (mode == APP_MODE_ALARM)
  {
    *alarm_link = word;
    __DMB();
    *normal_link = word;
  }
  else
  {
    *normal_link = word;
    __DMB();
    *alarm_link = word;
  }
  /* 等写入完成，再记录请求并恢复原中断屏蔽状态；relinks 增加不是硬件切换完成的回执。 */
  __DSB();
  ++g_dma_graph.relinks;
  __set_PRIMASK(primask);
  return true;
}
