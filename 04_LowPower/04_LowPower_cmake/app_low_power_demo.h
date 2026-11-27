#ifndef APP_LOW_POWER_DEMO_H
#define APP_LOW_POWER_DEMO_H

#include "mx_def.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 在 mx_system_init() 成功后初始化测评串口，并注册 B1 的 EXTI13 回调。
 * @retval SYSTEM_OK 串口和按键回调就绪，可以开始测评。
 * @retval SYSTEM_PERIPHERAL_ERROR 串口初始化或回调注册失败。
 */
system_status_t App_LowPowerDemo_Init(void);

/**
 * @brief 在主循环执行一轮 STOP1 测评：入睡提示、请求休眠、恢复时钟并输出本轮结果。
 */
void App_LowPowerDemo_Process(void);

#ifdef __cplusplus
}
#endif

#endif
