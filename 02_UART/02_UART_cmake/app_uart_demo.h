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
  * @brief  在 mx_system_init() 成功后调用，启用串口打印并启动第一次 DMA 接收。
  * @retval SYSTEM_OK 接收已启动；仅看到启动横幅，并不代表已经成功接收数据。
  * @retval SYSTEM_PERIPHERAL_ERROR 未取得 USART2 句柄、标准输出初始化失败或接收未能启动。
  */
system_status_t App_UartDemo_Init(void);

/**
  * @brief  放在主循环中调用，不要放进中断。没有接收或错误事件时直接返回；
  *         有事件时处理诊断输出、回显和重新接收，所以它不是一个随时立即返回的接口。
  */
void App_UartDemo_Process(void);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* APP_UART_DEMO_H */
