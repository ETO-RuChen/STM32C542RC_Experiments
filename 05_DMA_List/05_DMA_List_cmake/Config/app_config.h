#ifndef APP_CONFIG_H
#define APP_CONFIG_H

/* 启动时等待 USART2 发送器就绪的超时。 */
#define APP_UART_TIMEOUT_MS        100U

/*
 * TIM2 内核时钟为 144 MHz。PSC=143 后计数时钟为 1 MHz，ARR=999
 * 从 0 数到 ARR=999 共 1000 个计数，即 1 kHz PWM/更新请求；
 * 处于波形节点时每毫秒取一个 CCR1 样本。这里记录设计值，app_run() 会核对实值。
 */
#define APP_TIM_KERNEL_HZ          144000000U
#define APP_PWM_PRESCALER          143U
#define APP_PWM_FREQUENCY_HZ        1000U
#define APP_PWM_PERIOD_COUNTS      1000U

/* 正常模式三段 PWM 时长：1 s 渐亮、1 s 渐暗、500 ms 全暗。
 * 暗态节点反复读同一个零，不必另备 500 个相同的样本。 */
#define APP_FADE_UP_MS              1000U
#define APP_FADE_DOWN_MS            1000U
#define APP_DARK_HOLD_MS            500U

/* 报警模式波形：75 ms 亮/75 ms 灭，共闪烁 4 次。 */
#define APP_ALARM_HALF_PERIOD_MS    75U
#define APP_ALARM_FLASH_COUNT       4U

/* 这是对本头文件设计常量的编译期核对，不替代 app_run() 对实际 TIM2 配置的检查。 */
_Static_assert(APP_TIM_KERNEL_HZ / (APP_PWM_PRESCALER + 1U)
               / APP_PWM_PERIOD_COUNTS == APP_PWM_FREQUENCY_HZ,
               "PWM clock constants are inconsistent");

#endif
