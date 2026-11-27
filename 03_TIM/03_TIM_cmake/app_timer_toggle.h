#ifndef APP_TIMER_TOGGLE_H
#define APP_TIMER_TOGGLE_H

#include "mx_def.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 在 mx_system_init() 成功后调用一次。返回 SYSTEM_OK 表示 TIM6 已启动；主循环只需等待中断。 */
system_status_t App_TimerToggle_Init(void);

#ifdef __cplusplus
}
#endif

#endif
