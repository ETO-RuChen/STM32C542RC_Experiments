/**
  ******************************************************************************
  * file           : app_uart_demo.c
  * brief          : UART printf, DMA receive and DMA echo demo.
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
static uint8_t g_UartRxBuffer[APP_UART_RX_BUFFER_SIZE];
static uint8_t g_UartTxBuffer[APP_UART_TX_BUFFER_SIZE] = ECHO_PREFIX;

_Static_assert(sizeof(ECHO_PREFIX) - 1U + APP_UART_RX_BUFFER_SIZE + 2U <= APP_UART_TX_BUFFER_SIZE,
               "TX buffer must hold the prefix, a full RX frame and CRLF");

static volatile uint32_t g_UartRxLength;
static volatile hal_uart_rx_event_types_t g_UartRxEvent;
static volatile uint8_t g_UartRxFrameReady;
static volatile uint8_t g_UartTxDmaBusy;
static volatile uint8_t g_UartErrorDetected;

static hal_status_t App_UartStartDmaReceive(void)
{
  return HAL_UART_ReceiveToIdle_DMA_Opt(g_pUartHandle, g_UartRxBuffer, sizeof(g_UartRxBuffer),
                                        HAL_UART_OPT_DMA_RX_IT_NONE);
}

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

static void App_UartWaitTxDmaDone(void)
{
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

system_status_t App_UartDemo_Init(void)
{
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

  if (App_UartStartDmaReceive() != HAL_OK)
  {
    App_UartWaitTxDmaDone();
    printf("[UART] Failed to restart DMA reception.\r\n");
  }
}

void HAL_UART_TxCpltCallback(hal_uart_handle_t *huart)
{
  if (huart == g_pUartHandle)
  {
    g_UartTxDmaBusy = 0U;
  }
}

void HAL_UART_RxCpltCallback(hal_uart_handle_t *huart, uint32_t size_byte, hal_uart_rx_event_types_t rx_event)
{
  if (huart == g_pUartHandle)
  {
    g_UartRxLength = size_byte > sizeof(g_UartRxBuffer) ? sizeof(g_UartRxBuffer) : size_byte;
    g_UartRxEvent = rx_event;
    g_UartRxFrameReady = 1U;
  }
}

void HAL_UART_ErrorCallback(hal_uart_handle_t *huart)
{
  if (huart == g_pUartHandle)
  {
    if (HAL_UART_GetTxState(huart) == HAL_UART_TX_STATE_IDLE)
    {
      g_UartTxDmaBusy = 0U;
    }
    g_UartErrorDetected = 1U;
  }
}
