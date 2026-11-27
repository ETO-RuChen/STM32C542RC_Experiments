/**
  ******************************************************************************
  * file           : app_uart_demo.c
  * brief          : USART2 测评：电脑发一段数据，板子显示内容，再通过 DMA 原样回显。
  * 阅读顺序：App_UartDemo_Init 挂好第一次接收 → 文件末尾的 RxCplt 回调报告收到的一帧
  * → 主循环调用 App_UartDemo_Process 打印、回显并接收下一帧。回调不负责打印。
  ******************************************************************************
  */
#include "app_uart_demo.h"
#include "mx_basic_stdio_app.h"

#include <stdio.h>
#include <string.h>

#define APP_UART_RX_BUFFER_SIZE      64U
#define APP_UART_TX_BUFFER_SIZE      96U
#define APP_UART_TX_DONE_TIMEOUT_MS  1000U
#define ECHO_PREFIX                  "Echo by DMA: "

static hal_uart_handle_t *g_pUartHandle;
/* RX 交给 DMA 写，收完后交给主循环读。TX 单独存放回显内容，因此回显还在发送时，
 * RX 就可以重新接收；下次回显要等上次发送完成，不能提前覆盖 TX。 */
static uint8_t g_UartRxBuffer[APP_UART_RX_BUFFER_SIZE];
static uint8_t g_UartTxBuffer[APP_UART_TX_BUFFER_SIZE] = ECHO_PREFIX;

_Static_assert(sizeof(ECHO_PREFIX) - 1U + APP_UART_RX_BUFFER_SIZE + 2U <= APP_UART_TX_BUFFER_SIZE,
               "TX buffer must hold the prefix, a full RX frame and CRLF");

/* 调试时，FrameReady 为 1 表示 Length 和 Event 描述同一帧；TxDmaBusy 表示回显尚未结束。
 * 这些值由中断和主循环共同读写，单独的 RX/TX 缓冲及每次只接一帧才是防止数据被覆盖的原因。 */
static volatile uint32_t g_UartRxLength;
static volatile hal_uart_rx_event_types_t g_UartRxEvent;
static volatile uint8_t g_UartRxFrameReady;
static volatile uint8_t g_UartTxDmaBusy;
static volatile uint8_t g_UartErrorDetected;

/**
  * @brief 将 RX 缓冲区交给 USART2 的 DMA，开始接收下一帧，不等待数据到达。
  * @return HAL 接收启动状态；HAL_OK 表示已启动，其他值由底层原样返回。
  */
static hal_status_t App_UartStartDmaReceive(void)
{
  /* 本次接收两种常见结束条件：收到部分字节后线路空闲（IDLE），或 64 字节收满（TC）。
   * 回车符不是结束条件。“IT_NONE”仅关闭可选的 DMA 中断，如半传输，不会关掉收帧通知。 */
  return HAL_UART_ReceiveToIdle_DMA_Opt(g_pUartHandle, g_UartRxBuffer, sizeof(g_UartRxBuffer),
                                        HAL_UART_OPT_DMA_RX_IT_NONE);
}

/**
  * @brief 把接收结束原因转换成串口日志中的事件名。
  * @param[in] event HAL 在接收完成回调中提供的事件类型。
  * @return 只读的事件名称；未识别的事件返回 "UNKNOWN"。
  */
static const char *App_UartRxEventToString(hal_uart_rx_event_types_t event)
{
  switch (event)
  {
    case HAL_UART_RX_EVENT_IDLE:       return "IDLE";
    case HAL_UART_RX_EVENT_TC:         return "TRANSFER_COMPLETE";
    case HAL_UART_RX_EVENT_RTO:        return "TIMEOUT";
    case HAL_UART_RX_EVENT_CHAR_MATCH: return "CHAR_MATCH";
    default:                           return "UNKNOWN";
  }
}

/**
  * @brief 在主循环中等上一次 DMA 回显结束，让后续打印和发送能安全使用 USART2。
  * @note 无回显在途时直接返回；超时则中止该次发送并打印提示，不重发上一帧。
  */
static void App_UartWaitTxDmaDone(void)
{
  /* printf 和 DMA 回显共用 USART2 的发送端。正常由发送完成中断放行；
   * 等满 1 秒还没结束，就先中止旧发送，再打印原因或改写 TX 缓冲。 */
  const uint32_t start_ms = HAL_GetTick();
  while (g_UartTxDmaBusy != 0U)
  {
    if (HAL_GetTick() - start_ms >= APP_UART_TX_DONE_TIMEOUT_MS)
    {
      (void)HAL_UART_AbortTransmit(g_pUartHandle);
      g_UartTxDmaBusy = 0U;
      printf("[UART] DMA echo timed out.\r\n");
      break;
    }
    HAL_Delay(1U);
  }
}

/**
  * @brief 使用已配置的 USART2 启用标准输出，打印串口设置并启动第一次 DMA 接收。
  * @retval SYSTEM_OK 已启动接收，可以进入主循环。
  * @retval SYSTEM_PERIPHERAL_ERROR 未取得串口句柄、标准输出初始化失败或未能启动接收。
  */
system_status_t App_UartDemo_Init(void)
{
  /* main 已初始化硬件。这里取得现有 USART2 的句柄，把 printf 接到串口；
   * 终端能看到横幅说明发送链路能工作，收到事件行和回显才测到了 DMA 收发。 */
  g_pUartHandle = mx_usart2_uart_gethandle();
  if ((g_pUartHandle == NULL) || (mx_basic_stdio_init() != SYSTEM_OK))
  {
    return SYSTEM_PERIPHERAL_ERROR;
  }

  printf("\r\n\r\n"
         "========================================\r\n"
         " STM32C542 UART communication demo\r\n"
         " USART2: PA2(TX), PA3(RX), 115200-8-N-1\r\n"
         " printf: enabled by mx_basic_stdio\r\n"
         " RX: DMA receive-to-idle callback\r\n"
         " TX: DMA echo after frame received\r\n"
         "========================================\r\n"
         "Send text from serial terminal, then press Enter.\r\n\r\n");

  if (App_UartStartDmaReceive() != HAL_OK)
  {
    printf("[UART] Failed to start DMA reception.\r\n");
    return SYSTEM_PERIPHERAL_ERROR;
  }
  return SYSTEM_OK;
}

/**
  * @brief 处理回调留下的事件：报告错误；若有完整帧，打印 ASCII/HEX 并启动 DMA 回显。
  * @note 仅由主循环调用。无事件立即返回，处理事件后尝试重新启动接收。
  */
void App_UartDemo_Process(void)
{
  if ((g_UartRxFrameReady == 0U) && (g_UartErrorDetected == 0U))
  {
    return;
  }

  App_UartWaitTxDmaDone();
  if (g_UartErrorDetected != 0U)
  {
    g_UartErrorDetected = 0U;
    printf("[UART] Error detected, restart DMA reception.\r\n");
  }

  if (g_UartRxFrameReady != 0U)
  {
    const uint32_t length = g_UartRxLength;
    g_UartRxFrameReady = 0U;

    /* 例如发送十六进制 41 00 0A：ASCII 显示 A..，HEX 显示 41 00 0A。
     * 点号只为了可读，不会改写 RX；即使中间有 00，也按 length 继续读。 */
    printf("[UART] RX event: %s, length: %lu byte(s)\r\n",
           App_UartRxEventToString(g_UartRxEvent), (unsigned long)length);
    printf("[UART] RX ASCII: ");
    for (uint32_t index = 0U; index < length; ++index)
    {
      const uint8_t byte = g_UartRxBuffer[index];
      putchar((byte >= 0x20U && byte <= 0x7EU) ? byte : '.');
    }
    printf("\r\n[UART] RX HEX  : ");
    for (uint32_t index = 0U; index < length; ++index)
    {
      printf("%02X ", (unsigned)g_UartRxBuffer[index]);
    }
    printf("\r\n");

    /* TX 开头已经有提示文字，不发送它的字符串结束符。在它后面拼接 length 个原始字节
     * 和 CRLF；若接收内容本身带换行，也会原样保留。标志要在启动 DMA 前设好。 */
    const uint32_t prefix_length = sizeof(ECHO_PREFIX) - 1U;
    memcpy(g_UartTxBuffer + prefix_length, g_UartRxBuffer, length);
    memcpy(g_UartTxBuffer + prefix_length + length, "\r\n", 2U);
    g_UartTxDmaBusy = 1U;
    if (HAL_UART_Transmit_DMA(g_pUartHandle, g_UartTxBuffer, prefix_length + length + 2U) != HAL_OK)
    {
      g_UartTxDmaBusy = 0U;
      printf("[UART] DMA echo failed.\r\n");
    }
  }

  /* 正常帧已用完，或主循环已处理错误，都要再挂一次 RX。处理期间没有第二个接收
   * 缓冲：测评时等回显后再发下一段，不要把这个例程当作连续无损的接收器。 */
  if (App_UartStartDmaReceive() != HAL_OK)
  {
    App_UartWaitTxDmaDone();
    printf("[UART] Failed to restart DMA reception.\r\n");
  }
}

/**
  * @brief 在 USART2 发送完成中断回调中清除回显忙标志，允许主循环复用 TX 缓冲区。
  * @param[in] huart HAL 传入的串口句柄；其他串口的回调会被忽略。
  */
void HAL_UART_TxCpltCallback(hal_uart_handle_t *huart)
{
  if (huart == g_pUartHandle)
  {
    g_UartTxDmaBusy = 0U;
  }
}

/**
  * @brief 在接收完成中断回调中记录这一帧的长度和结束原因，通知主循环读取 RX 缓冲区。
  * @param[in] huart HAL 传入的串口句柄；只处理本实验的 USART2。
  * @param[in] size_byte 本次 DMA 已接收的字节数，保存时不超过 RX 缓冲区容量。
  * @param[in] rx_event 接收结束原因；本实验的 IDLE 表示线路空闲，TC 表示缓冲区收满。
  */
void HAL_UART_RxCpltCallback(hal_uart_handle_t *huart, uint32_t size_byte, hal_uart_rx_event_types_t rx_event)
{
  /* 中断只记录结果：先存有效字节数和结束原因，再用 Ready 通知主循环。
   * 不在这里重启 RX，否则下一帧可能改写主循环还没来得及打印的字节。 */
  if (huart == g_pUartHandle)
  {
    g_UartRxLength = size_byte > sizeof(g_UartRxBuffer) ? sizeof(g_UartRxBuffer) : size_byte;
    g_UartRxEvent = rx_event;
    g_UartRxFrameReady = 1U;
  }
}

/**
  * @brief 标记串口错误，留给主循环报告并重启接收，不在中断里打印。
  * @param[in] huart HAL 报错的串口句柄；只检查 USART2 的发送状态。
  */
void HAL_UART_ErrorCallback(hal_uart_handle_t *huart)
{
  /* 出错的可能是接收，不等于发送也结束了。只有 HAL 确认 TX 空闲才解除 Busy；
   * 打印错误、重新挂接收都留给主循环。 */
  if (huart == g_pUartHandle)
  {
    if (HAL_UART_GetTxState(huart) == HAL_UART_TX_STATE_IDLE)
    {
      g_UartTxDmaBusy = 0U;
    }
    g_UartErrorDetected = 1U;
  }
}
