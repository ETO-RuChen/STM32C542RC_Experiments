#ifndef APP_TIMER_TOGGLE_H
#define APP_TIMER_TOGGLE_H

#include "mx_def.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 在 mx_system_init() 成功后启动 TIM6 更新中断测评。
 * @retval SYSTEM_OK 定时器已启动，主循环可以等待中断。
 * @retval SYSTEM_PERIPHERAL_ERROR 定时器启动失败。
 */
system_status_t App_TimerToggle_Init(void);

#ifdef __cplusplus
}
#endif

#endif
