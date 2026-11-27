#ifndef PWM_WAVEFORM_H
#define PWM_WAVEFORM_H

#include <stdbool.h>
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

/* N2、N4、A2 的数据源。数组元素是要写入 TIM2->CCR1 的比较值，不是
 * 占空比的百分数。节点使用 sizeof(数组) 传入字节数，每个样本占 4 字节。 */
extern uint32_t fade_up[FADE_UP_SAMPLES];
extern uint32_t fade_down[FADE_DOWN_SAMPLES];
extern uint32_t alarm_flash[ALARM_SAMPLES];

/** 在建链阶段填表一次。若渐变样本超出允许的 CCR1 上限，返回 false，
 * 调用者按 APP_FAULT_WAVEFORM 停机；报警表只取 0 和峰值两种已知值。 */
bool pwm_waveform_init(void);

#endif
