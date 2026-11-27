/**
  ******************************************************************************
  * file           : app_uart_demo.h
  * brief          : 串口测评的两个入口：启动时初始化一次，随后在主循环持续处理结果。
  ******************************************************************************
  */

/* Define to prevent recursive inclusion -------------------------------------*/
#ifndef APP_UART_DEMO_H
#define APP_UART_DEMO_H

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/* Includes ------------------------------------------------------------------*/
#include "mx_hal_def.h"

/* Exported types ------------------------------------------------------------*/
/* Exported constants --------------------------------------------------------*/
/* Exported macros -----------------------------------------------------------*/
/* Exported functions ------------------------------------------------------- */

/**
  * @brief 在 mx_system_init() 成功后调用一次，启用串口打印并启动第一次 DMA 接收。
  * @retval SYSTEM_OK 接收已启动，可以调用 App_UartDemo_Process()。
  * @retval SYSTEM_PERIPHERAL_ERROR 串口打印或 DMA 接收未准备好。
  */
system_status_t App_UartDemo_Init(void);

/**
  * @brief 在主循环中轮询串口事件，处理诊断输出、DMA 回显和后续接收。
  * @note 无事件立即返回；有事件时可能等候发送完成，不要从中断中调用。
  */
void App_UartDemo_Process(void);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* APP_UART_DEMO_H */
