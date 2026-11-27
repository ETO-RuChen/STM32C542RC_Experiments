#ifndef APP_LOW_POWER_DEMO_H
#define APP_LOW_POWER_DEMO_H

#include "mx_def.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 在 mx_system_init() 后初始化测评串口并注册 B1 回调；只有返回 SYSTEM_OK 才开始测评。 */
system_status_t App_LowPowerDemo_Init(void);
/* 在主循环里每调用一次就运行一轮：提示 → 尝试 STOP1 → 唤醒后恢复时钟、报告结果。 */
void App_LowPowerDemo_Process(void);

#ifdef __cplusplus
}
#endif

#endif
