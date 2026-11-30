/**
 * @file dma_graph.c
 * @brief 在一个 LPDMA1_CH0 上构建 UART/TIM 混合节点图并支持运行时改链。
 *
 * app_run() 上电时依次调用 dma_graph_build()、dma_graph_start()。前者把日志和
 * 亮度样本编排成八个节点，后者从 N1 启动硬件。PWM 节点等 TIM2 发请求，
 * 将一个 32 位样本写入 CCR1；日志节点等 USART2 发请求，将一个字节写入 TDR。
 * B1 按键回调通过 dma_graph_request_mode() 改写 SRAM 中的出口链接。DMA 装载
 * 出口节点时会把当时的 CLLR 读入通道。若按键到来时旧链接已装载，本轮仍可沿
 * 旧链接走；等 DMA 再次装载被改过的出口节点，才会按新链接进入目标环。
 */
#include "dma_graph.h"
#include "app_main.h"
#include "app_config.h"
#include "pwm_waveform.h"
#include "mx_tim2.h"
#include "stm32c5xx_ll_tim.h"
#include "stm32c5xx_ll_usart.h"
#include <string.h>

/** 调试器可在 DMA 工作时查看统计；发生错误时保留第一次中断的寄存器现场。 */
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
 * _Alignas(4) 让首节点从 4 字节边界开始。节点要跨函数调用保留，且按键中断会
 * 改写 N6/A2 的链接，所以把 nodes[] 放在 CPU 可写、DMA 可读的 SRAM。
 * 节点记录的源地址可以另指向 Flash 中的日志字符串或 SRAM 中的亮度表。
 */
_Alignas(4) static hal_dma_node_t nodes[NODE_COUNT];

/* 启动 API 从 normal_q 取首节点。硬件随后直接读取 nodes[] 中的后继链接。 */
static hal_q_t normal_q;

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
 * branch_words 保存 HAL 建环时写入两个出口的完整链接值。切换模式时要同时保留：
 *
 *   高位的 LL_DMA_UPDATE_ALL：
 *       告诉 DMA 加载后继节点的 CTR1/CTR2/CBR1/CSAR/CDAR/CLLR；
 *
 *   低位的 DMA_CLLR_LA：
 *       保存后继节点在 CLBAR 基地址窗口内的地址偏移。
 *
 * DMA 通道的 CLBAR 提供剩余高位，所以八个节点必须在同一个 64 KiB 地址窗口内。
 */
static uint32_t branch_words[2];

/* 为调用者的改链请求标记就绪状态；启动成功后才可改动正在执行的图。 */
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
  /* app_diagnostics.c 的 IRQ 包装函数先把句柄传到这里。句柄是 HAL 的软件对象，
   * GetLLInstance() 从中取出对应通道的硬件寄存器地址。返回包装函数后，真正的
   * HAL_DMA_IRQHandler() 才会处理错误标志、复位出错通道，再调用 graph_error()。 */
  DMA_Channel_TypeDef *channel = HAL_DMA_GetLLInstance(hdma);
  /* 包装函数可能接到其他通道或其他原因的中断。这里只在本图第一次看到以下任一
   * 错误时取样：DTEF 表示搬运数据出错，ULEF 表示读取后继描述符出错，USEF 表示
   * 通道配置出错。按位与的结果为 0 表示这三种标志都没有置位。 */
  if ((hdma != graph_dma) || (g_dma_graph.error_snapshot_valid != 0U)
      || ((channel->CSR & (DMA_CSR_DTEF | DMA_CSR_ULEF | DMA_CSR_USEF)) == 0U))
  {
    return;
  }

  /* 调试时先看 CSR 中的错误位，再看 CCR 的通道使能和中断使能位。CBR1.BNDT 是
   * 当时剩余的字节数；结合 CTR1 的宽度、递增方式和 CTR2 的请求源，就能判断
   * 出错时的传输配置对应串口日志还是 PWM 样本。 */
  g_dma_graph.error_csr = channel->CSR;
  g_dma_graph.error_ccr = channel->CCR;
  g_dma_graph.error_cbr1 = channel->CBR1;
  g_dma_graph.error_ctr1 = channel->CTR1;
  g_dma_graph.error_ctr2 = channel->CTR2;
  /* CLLR 是通道当时持有的后继链接，CSAR/CDAR 是当时的源/目的地址。例如 CDAR
   * 指向 USART2->TDR 时可沿日志节点查数据地址，ULEF 置位时优先核对 CLLR。
   * 这里依次读通道寄存器，全数存好才置 valid，后续中断将保留这份首错记录。 */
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
  /* 此时 HAL 已将错误位累积到句柄的 last_error_codes。计数器统计进入回调的次数，
   * 一次回调可以带多个错误位，因此仍要单独保存位图；硬件原始值看上一函数的快照。 */
  ++g_dma_graph.error_count;
  g_dma_graph.error_codes = HAL_DMA_GetLastErrorCodes(hdma);
  /* app_fault() 同时记录“DMA 运行期故障”和这份位图，随后 CPU 停在故障等待循环，
   * 方便在调试器里结合 error_csr、error_cllr 等字段回看原因。 */
  app_fault(APP_FAULT_DMA_RUNTIME, g_dma_graph.error_codes);
}

/* 一项 UART_LOG 发送一行；PWM_SAMPLES 顺序读取波形；DARK_HOLD 反复读取同一个零。 */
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
   * 先在栈上的 config 填清楚一次任务，最后由 HAL 编码进持久的 nodes[index]。
   * 本例使用完整的静态节点，六个寄存器字按固定顺序排列。即使上一项发的是串口
   * 字节，下一项也能从自己的记录里装入 TIM2 请求、32 位宽度和一组新的数据地址。
   */
  hal_dma_node_config_t config = {0};
  /* kind 决定两件事：PWM_SAMPLES 与 DARK_HOLD 都写定时器，但只有前者换样本。
   * data 已经是源数据的地址；&TIM2->CCR1 和 &USART2->TDR 则是两个可写寄存器的
   * 地址。这里取地址供 DMA 以后使用，此刻 CPU 不读样本，也不向寄存器写数据。 */
  const bool timer = kind != UART_LOG;
  const uint32_t source = (uint32_t)data;
  const uint32_t destination = timer ? (uint32_t)&TIM2->CCR1 : (uint32_t)&USART2->TDR;

  /*
   * request 决定通道等谁通知它搬下一份数据。PWM 节点等 TIM2 更新，本工程每
   * 1 ms 取一个样本；日志节点等 USART2 发送端可以接收下一个字节。后续的
   * dma_graph_start() 会在两个外设侧开放请求，每个时刻由当前节点选择其中一路。
   */
  config.xfer.request = timer ? HAL_LPDMA1_REQUEST_TIM2_UPD : HAL_LPDMA1_REQUEST_USART2_TX;

  /* 两种任务都从存储器读、向外设写。实际读哪里、写哪里由下面的两个地址指定。 */
  config.xfer.direction = HAL_DMA_DIRECTION_MEMORY_TO_PERIPH;

  /*
   * 地址增量按下面选的宽度计算。N2 从 fade_up[0] 读起，然后依次读 +4、+8 字节
   * 处的样本；UART_LOG 依次读 +1、+2 字节处的字符。N6 只存了一份 dark_zero，
   * 固定源地址便能用同一个 0 维持 500 个更新节拍，无需分配 500 个零。
   */
  config.xfer.src_inc = kind == DARK_HOLD ? HAL_DMA_SRC_ADDR_FIXED : HAL_DMA_SRC_ADDR_INCREMENTED;

  /*
   * 外设数据寄存器地址必须固定：
   *   - USART2->TDR 每个字节都写同一个地址；
   *   - TIM2->CCR1 每个 32-bit 样本也都写同一个地址。
   */
  config.xfer.dest_inc = HAL_DMA_DEST_ADDR_FIXED;

  /*
   * BYTE 是 1 字节，WORD 在这里是 4 字节。源和目的都设成相同宽度，因此一条
   * 长 16 字节的日志需要 16 次字节搬运，而 16 字节的波形对应 4 个 CCR1 样本。
   */
  config.xfer.src_data_width = timer ? HAL_DMA_SRC_DATA_WIDTH_WORD : HAL_DMA_SRC_DATA_WIDTH_BYTE;
  config.xfer.dest_data_width = timer ? HAL_DMA_DEST_DATA_WIDTH_WORD : HAL_DMA_DEST_DATA_WIDTH_BYTE;

  /* config 先清零，对应的默认行为是由 DMA 按块长计数、按硬件请求搬运、屏蔽额外触发器。
   * xfer_event_mode 选择队列末项的完成事件。两个环的尾项一直有后继，应用也未
   * 开启传输完成中断；从当前节点走到下一节点只依赖 DMA 读取 CLLR。 */
  config.xfer_event_mode = HAL_DMA_LINKEDLIST_XFER_EVENT_Q;

  /* size_byte 始终按字节计数。例如 N2 的 fade_up 有 1000 个 uint32_t，传入的
   * sizeof(fade_up) 是 4000：DMA 每次搬 4 字节，1000 次更新后才转入下一节点。 */
  config.src_addr = source;
  config.dest_addr = destination;
  config.size_byte = size;

  /*
   * 这些检查尽量在构图阶段暴露错误：
   *   - 节点下标不能越界；
   *   - DMA block size 不能为 0，也不能超过 CBR1 可表达的范围；
   *   - 32-bit TIM2 节点的源、目的地址和长度必须 4 字节对齐。
   *
   * 对 4 字节对齐的数，最低两位都是 0。先按位或三个值，再用 & 3U 检查，任一
   * 地址或长度有低位置位就能发现。UART 按字节搬运，无需这个额外限制。失败时
   * 把 index 记入 fault_detail，调试器可以直接查出构图时停在哪个节点。
   */
  if ((index >= NODE_COUNT) || (size == 0U) || (size > 65535U)
      || (timer && (((source | destination | size) & 3U) != 0U)))
  {
    app_fault(APP_FAULT_NODE_BUILD, index);
  }

  /*
   * HAL 将 config 编码成 CTR1、CTR2、CBR1、CSAR、CDAR 的内存镜像，将第六个
   * 字 CLLR 清零并记录节点类型。此时 N2 已知道怎样搬整张渐亮表，仍不知道下个
   * 节点是 N3；这条连接要等 build_ring() 建立。config 返回后可释放，数据和
   * nodes[] 则必须一直保留到 DMA 用完。HAL 若返回错误，app_check_status() 停机。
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
  /* 例如 A1 的 "[ALARM] Active\r\n" 含 16 个待发送字节。strlen() 计入回车和
   * 换行，遇到末尾 '\0' 就停止；因而终端会换行，DMA 也不会把字符串结束符发出去。
   * 描述符只存 text 的地址和长度；调用处用字符串常量，函数返回后数据依然有效。 */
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
  /* 1. 创建软件队列：首尾设为空、数量归零，并告诉通用 HAL_Q 如何读写 DMA 节点
   *    的后继字段。这里“线性”描述单个节点的寻址格式，链接字从节点起点向后
   *    20 字节，即 regs[5]。几个这样的节点能通过改变后继连接成环。 */
  app_check_status(HAL_Q_Init(queue, &HAL_DMA_LinearAddressing_DescOps), APP_FAULT_QUEUE_BUILD);
  for (uint32_t index = first; index <= last; ++index)
  {
    /* 2. 以正常环为例，第一次把 N1 同时记作头、尾；第二次把 N2 的链接地址和
     *    更新位写入 N1 的 CLLR，再把队尾移到 N2。DMA 顺着这条链接找到的是 N2
     *    描述符，再从 N2 的 CSAR 找到 fade_up 样本。依次插到 N6 后已有 N1→…→N6。 */
    app_check_status(HAL_Q_InsertNode_Tail(queue, &nodes[index]), APP_FAULT_QUEUE_BUILD);
  }
  /* 3. 将尾节点的后继写成头节点，正常环得到 N6→N1，告警环得到 A2→A1。这样
   *    DMA 每次做完尾项就有地方继续取任务。任一步 HAL 调用失败都在此构图阶段
   *    停住，避免启动一个只接好一部分的环。 */
  app_check_status(HAL_Q_SetCircularLinkQ_Head(queue), APP_FAULT_QUEUE_BUILD);
}

/**
 * @brief 准备波形表，构建正常、报警两组共八个节点，保存各环的出口链接。
 * @pre mx_system_init() 已成功，并已将 TIM2 更新请求绑定到 DMA 通道。
 * @note 由 app_run() 在启动时调用一次；本函数只建链，不产生 PWM 或串口输出。
 */
void dma_graph_build(void)
{
  /* DMA 找后继时，从 CLBAR 取地址高 16 位，从链接字 CLLR 取低位偏移。
   * 本芯片的 SRAM1、SRAM2 各 32 KiB，合起来正好是 0x20000000～0x2000FFFF。
   * nodes[] 连续存放，所以只要首地址按 4 字节对齐，且整个数组都落在这段 SRAM，
   * 同一个 CLBAR 就能覆盖八个节点。sizeof 的单位是字节，减 1 才是数组占用的
   * 最后一个地址。下面保存这对地址，调试时可用它核对描述符在 RAM 中的位置。 */
  const uint32_t first = (uint32_t)&nodes[0];
  const uint32_t last = first + sizeof(nodes) - 1U;
  if (((first & 3U) != 0U) || (first < SRAM1_BASE) || (last >= SRAM2_BASE + SRAM2_SIZE))
  {
    app_fault(APP_FAULT_NODE_MEMORY, first);
  }
  g_dma_graph.first_address = first;
  g_dma_graph.last_address = last;

  /* CPU 在上电时把亮度值算进三张表。下面构建节点只记录表的地址和字节数；
   * 亮度数据留在原数组，等 DMA 真正执行 N2、N4 或 A2 时再逐项读取。 */
  pwm_waveform_init();

  /*
   * 顺着这行表达式读：mx_tim2_gethandle() 取得 TIM2 的 HAL 句柄，hdma[] 按请求
   * 类型存放 DMA 句柄，HAL_TIM_DMA_ID_UPD 选中“定时器更新”这一项。生成的
   * mx_tim2_init() 已用 HAL_TIM_SetDMA() 把 LPDMA1_CH0 放在这里。
   * 由此取得通道后，应用会把自己的 normal_q 交给启动函数；因此入口是 N1。
   * N1 自己的请求源是 USART2_TX，从 TIM2 取得句柄并不限定每个节点的请求源。
   */
  graph_dma = mx_tim2_gethandle()->hdma[HAL_TIM_DMA_ID_UPD];

  /* 先登记出错时要调用的函数。这里只把 graph_error 的函数地址交给 HAL；
   * 通道的错误中断开关要等 dma_graph_start() 启动通道后再打开。 */
  app_check_status(HAL_DMA_RegisterXferErrorCallback(graph_dma, graph_error), APP_FAULT_DMA_CONFIG);

  /* N1 → N2 可以看出同一条 DMA 通道怎样换工作：N1 每收到一次串口发送请求，
   * 就把字符串的下一字节写进 TDR；最后一字节交给串口后，DMA 可以转入 N2。
   * 此时串口可能还在发送末尾的位，DMA 已经可以等待 TIM2 的更新请求。
   * N2 顺序播放 fade_up 约 1 秒，整张表播完才轮到 N3 发“LED Max”。N4 播放
   * fade_down，N5 报告渐暗结束；相邻日志之间的时间就是这段波形的播放时间量级。 */
  uart_node(N1, "[NORMAL] Cycle Start\r\n");
  build_node(N2, PWM_SAMPLES, fade_up, sizeof(fade_up));
  uart_node(N3, "[NORMAL] LED Max\r\n");
  build_node(N4, PWM_SAMPLES, fade_down, sizeof(fade_down));
  uart_node(N5, "[NORMAL] Cycle Done\r\n");
  /* N6 的源固定为同一个 dark_zero。500 ms × 1000 次/秒 ÷ 1000 = 500 次请求，
   * 每次搬 4 字节，因此块长填 2000 字节。源地址一直不动，只需分配一个零值。 */
  build_node(N6, DARK_HOLD, &dark_zero,
             APP_DARK_HOLD_MS * APP_PWM_FREQUENCY_HZ / 1000U * sizeof(dark_zero));

  /* 前六次建节点只填好各自怎样搬。现在才把六个描述符连成 N1→…→N6→N1。
   * node_nbr 是队列节点数；写入诊断区，下面再把报警环的两个节点加进来。 */
  build_ring(&normal_q, N1, N6);
  g_dma_graph.node_count = normal_q.node_nbr;

  /* 一圈报警由 A1 发一行日志，A2 播放整张闪烁表。四次亮灭已经排在表内，
   * 每次亮、灭各 75 个样本，所以一个 A2 节点就能播放 (75 + 75) × 4 = 600 个样本。 */
  uart_node(A1, "[ALARM] Active\r\n");
  build_node(A2, PWM_SAMPLES, alarm_flash, sizeof(alarm_flash));

  /* alarm_q 是 HAL 建环时使用的本地队列对象，记录首节点、节点数等信息。
   * 实际用于跳转的链接已写入静态数组 nodes[A1]、nodes[A2]，函数返回后依然有效。
   * normal_q 则要保留到下一步启动，因为启动 API 还要从它取得 N1 的地址。 */
  hal_q_t alarm_q;
  build_ring(&alarm_q, A1, A2);
  g_dma_graph.node_count += alarm_q.node_nbr;

  /* 数组按“想进入哪个模式”索引：NORMAL 取 N6 中指向 N1 的链接，ALARM 取 A2 中
   * 指向 A1 的链接。保存的是完整 CLLR 字。以 N6→A1 为例，只有地址还不够：还要
   * 告诉 DMA 从 A1 重载请求源、宽度、长度和地址等，否则通道可能沿用 N6 的参数。
   * 读调试器时可这样拆：若 A1 地址为 0x200002D4，指向它的链接字为 0xF80102D4。
   * 其中 0xF8010000 是更新位；0x02D4 配合 CLBAR 中的 0x20000000 找到 A1。
   * A1 实际放在哪里由链接器决定，所以程序取 HAL 已写好的值。 */
  branch_words[APP_MODE_NORMAL] = nodes[N6].regs[LL_DMA_NODE_CLLR_REG_OFFSET];
  branch_words[APP_MODE_ALARM] = nodes[A2].regs[LL_DMA_NODE_CLLR_REG_OFFSET];
}

/**
 * @brief 从正常环的 N1 启动单通道 DMA，打开 USART2 发送请求和 TIM2 PWM 输出。
 * @pre dma_graph_build() 已完成，SysTick 尚未暂停，以便等待发送器就绪时检查超时。
 * @note 启动成功后节点由硬件自行执行；未能启动时进入故障处理。
 */
void dma_graph_start(void)
{
  /* N1 的第一字节要送到串口，因此先准备 USART2。生成代码已设置波特率及
   * 发送方向 TE；LL_USART_Enable() 置 UE（外设总使能）。随后轮询 TEACK，等
   * USART2 确认发送器已经启用。这个标志和“一行日志已发送完毕”是两件事。 */
  LL_USART_Enable(USART2);
  /* HAL_GetTick() 的单位是毫秒；保存起点，每轮用无符号减法求已经过的时间。
   * 若超过配置的 100 ms 仍无应答，保存 ISR 状态寄存器，方便查看当时的标志。 */
  uint32_t wait_start = HAL_GetTick();
  while (LL_USART_IsActiveFlag_TEACK(USART2) == 0U)
  {
    if (HAL_GetTick() - wait_start > APP_UART_TIMEOUT_MS)
    {
      app_fault(APP_FAULT_UART_TX, USART2->ISR);
    }
  }
  /* 置 DMAT 后，USART2 有空间接收下一字节时能发出 TX DMA 请求。这一行只打开
   * 请求源；真正取哪个字符、写到哪个地址，由 LPDMA1_CH0 当前的描述符决定。 */
  LL_USART_EnableDMAReq_TX(USART2);

  /* 接下来硬件会自己读 SRAM。DMB 将前面对节点、波形表的写入排在后面的
   * 通道启动操作之前，使 DMA 首次取节点时能按此顺序观察这些写入。 */
  __DMB();

  /* HAL 从 normal_q.p_head_node 取得 N1 地址：高位写进通道的 CLBAR，低位和
   * 六个寄存器更新位写进 CLLR。它再清标志、关通道中断、将当前块长度置 0，
   * 最后使能通道。初始块没有待搬数据，硬件先取 N1，从中装入实际的日志长度。
   * 此调用只启动一次；以后 N1→N2 等跳转都由硬件沿 CLLR 完成。 */
  app_check_status(HAL_DMA_StartLinkedListXfer(graph_dma, &normal_q), APP_FAULT_DMA_START);

  /* 上一步用 silent 模式，已清除通道的中断使能位，因此这一步放在启动之后。
   * 只打开数据搬运错误 DTE、取链错误 ULE 和配置错误 USE。正常节点完成时 CPU
   * 无需进中断；出错才经 LPDMA1_CH0_IRQHandler() 走到已登记的 graph_error()。 */
  LL_DMA_EnableIT(HAL_DMA_GetLLInstance(graph_dma), LL_DMA_IT_DTE | LL_DMA_IT_ULE | LL_DMA_IT_USE);

  /* 调试时 starts 统计成功启动通道的次数。之后按 B1 只改链接，starts 应保持 1。 */
  ++g_dma_graph.starts;

  /* 置 TIM2 的 UDE，使更新事件能够发出 DMA 请求。和串口侧的 DMAT 一样，
   * 这是外设自己的开关。两边都开时，通道仍只响应当前节点选中的那一种请求：
   * N1 选 USART2_TX，N2 换成 TIM2_UPD。整条链始终使用同一个物理通道。 */
  LL_TIM_EnableDMAReq_UPDATE(TIM2);

  /* OC_StartChannel 打开 TIM2_CH1 的输出（PA5），HAL_TIM_Start 让计数器开始跑。
   * 生成代码已打开 CCR1 比较值预装载。以 N2 为例：计数器每 1 ms 产生更新事件，
   * DMA 响应这次请求，把下一样本写入 CCR1 的预装载寄存器；到下一次更新时，
   * 该值才成为 PWM 比较值。这样当前周期不会在数到一半时突然改变脉宽。 */
  hal_tim_handle_t *timer = mx_tim2_gethandle();
  app_check_status(HAL_TIM_OC_StartChannel(timer, HAL_TIM_CHANNEL_1), APP_FAULT_PWM_START);
  app_check_status(HAL_TIM_Start(timer), APP_FAULT_PWM_START);

  /* 两次 HAL 调用都成功才置位；app_run() 随后使能按键，回调可据此判断能否改链。 */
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
  /* mode 稍后要用作 branch_words[mode] 的下标，因此先检查它只能是 NORMAL 或
   * ALARM，并确认节点已建好、通道已启动。拒绝时只增加计数，调用者可识别失败。 */
  if (!graph_started || ((mode != APP_MODE_NORMAL) && (mode != APP_MODE_ALARM)))
  {
    ++g_dma_graph.rejected_relinks;
    return false;
  }

  /* 整个操作需要两次 SRAM 写入。先保存 CPU 目前的中断屏蔽状态，再暂时屏蔽
   * 可屏蔽中断，避免另一段中断处理插进两步之间。函数返回前按原值恢复：
   * 如果调用前就屏蔽着中断，返回时也应保持屏蔽。硬件 DMA 在此期间继续运行。 */
  uint32_t primask = __get_PRIMASK();
  __disable_irq();

  /* normal_link、alarm_link 分别指向 SRAM 里 N6、A2 的第六个寄存器字（下标 5）。
   * 给 *normal_link 赋值，就会改写 N6 描述符里供 DMA 下次装载的后继链接。
   * 指针指向 volatile 数据，要求编译器实际执行这些写入。word 来自建环时的备份，
   * NORMAL 时指向 N1，ALARM 时指向 A1，两次写入共用同一个完整链接字。 */
  volatile uint32_t *normal_link = &nodes[N6].regs[LL_DMA_NODE_CLLR_REG_OFFSET];
  volatile uint32_t *alarm_link = &nodes[A2].regs[LL_DMA_NODE_CLLR_REG_OFFSET];
  uint32_t word = branch_words[mode];

  if (mode == APP_MODE_ALARM)
  {
    /* 先让 A2 回 A1，再让 N6 去 A1。DMB 保证这两个写入的可见顺序：
     * DMA 一旦看到正常环的新出口，目标报警环已经可以自己循环。 */
    *alarm_link = word;
    __DMB();
    *normal_link = word;
  }
  else
  {
    /* 回正常模式时顺序反过来：先让 N6 回 N1，再让 A2 去 N1。这样从报警环
     * 跳入 N1 后，到达 N6 时就能按正常路径继续，无须再次按键。 */
    *normal_link = word;
    __DMB();
    *alarm_link = word;
  }

  /* DSB 等前面的显式写入完成，再记录请求并恢复中断。relinks 加 1 表示 CPU 已
   * 改好 SRAM。举例：若按键时硬件正在执行 N2，稍后装载 N6 时就能拿到新链接；
   * 若硬件已经把 N6 连同旧的 N6→N1 装进了通道，本圈结束仍会回 N1，可能要再走
   * 一圈才转入 A1。判断实际切入报警环的时刻，可以看串口何时出现 [ALARM] Active。 */
  __DSB();
  ++g_dma_graph.relinks;
  __set_PRIMASK(primask);
  return true;
}
