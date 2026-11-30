/**
 * @file app_config.h
 * @brief DMA 灯效的时间参数，以及应用与 TIM2 配置之间需要一致的数值。
 * @details 修改呼吸或闪烁的持续时间可直接改下面的毫秒数。修改定时器节拍时，
 *          在 CubeMX2 配置 TIM2 并重新生成，同时核对这里的采样频率和周期计数。
 */
#ifndef APP_CONFIG_H
#define APP_CONFIG_H

/* 启动阶段轮询 USART2 的 TEACK（发送器已就绪）标志。超过此时间仍未就绪，
 * dma_graph_start() 报告串口启动故障；相邻日志之间的间隔由 DMA 节点顺序决定。 */
#define APP_UART_TIMEOUT_MS        100U

/*
 * TIM2 内核时钟为 144 MHz。PSC=143 后计数时钟为 1 MHz，ARR=999
 * 从 0 数到 ARR=999 共 1000 个计数，即 1 kHz PWM/更新请求；
 * 处于波形节点时每毫秒取一个 CCR1 样本。这里记录设计值，app_run() 会核对实值。
 */
#define APP_TIM_KERNEL_HZ          144000000U  /**< TIM2 输入时钟，单位 Hz。 */
#define APP_PWM_PRESCALER          143U        /**< PSC 寄存器值；实际分频数为 PSC+1。 */
#define APP_PWM_FREQUENCY_HZ       1000U       /**< 每秒更新事件数，也是 PWM 节点的采样率。 */
#define APP_PWM_PERIOD_COUNTS      1000U       /**< 每周期计数刻度总数，等于 ARR+1。 */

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
