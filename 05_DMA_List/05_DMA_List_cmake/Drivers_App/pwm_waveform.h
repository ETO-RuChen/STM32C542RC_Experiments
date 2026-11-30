/**
 * @file pwm_waveform.h
 * @brief 灯效查找表及其大小。dma_graph.c 用这些数组的地址和字节数构造 PWM 节点。
 */
#ifndef PWM_WAVEFORM_H
#define PWM_WAVEFORM_H

#include <stdint.h>
#include "app_config.h"

/* 样本数 = 持续时间（ms）× TIM2 更新频率（Hz）/ 1000。默认 1 kHz
 * 时一个样本占 1 ms，两段渐变各 1000 个，报警为 2 × 75 × 4 = 600 个。 */
enum
{
  FADE_UP_SAMPLES = APP_FADE_UP_MS * APP_PWM_FREQUENCY_HZ / 1000U,
  FADE_DOWN_SAMPLES = APP_FADE_DOWN_MS * APP_PWM_FREQUENCY_HZ / 1000U,
  ALARM_HALF_SAMPLES = APP_ALARM_HALF_PERIOD_MS * APP_PWM_FREQUENCY_HZ / 1000U,
  ALARM_SAMPLES = 2U * ALARM_HALF_SAMPLES * APP_ALARM_FLASH_COUNT
};

/* 节点使用 sizeof(数组) 传入字节数，每个 CCR1 样本占 4 字节。 */
extern uint32_t fade_up[FADE_UP_SAMPLES];       /**< N2：从 0 逐步升至峰值。 */
extern uint32_t fade_down[FADE_DOWN_SAMPLES];   /**< N4：从峰值逐步降到 0。 */
extern uint32_t alarm_flash[ALARM_SAMPLES];    /**< A2：交替输出一段峰值和一段 0。 */

/**
 * @brief 填充以上三张表，供后续的 DMA 节点连续读取。
 * @note dma_graph_build() 在首次启动 DMA 前调用一次。之后两种灯效复用同一批样本，
 *       按键仅改变链表出口，无需在中断中重新计算或覆盖还在播放的表。
 */
void pwm_waveform_init(void);

#endif
