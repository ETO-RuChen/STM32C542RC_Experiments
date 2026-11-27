#ifndef PWM_WAVEFORM_H
#define PWM_WAVEFORM_H

#include <stdbool.h>
#include <stdint.h>
#include "app_config.h"

enum
{
  FADE_UP_SAMPLES = APP_FADE_UP_MS * APP_PWM_FREQUENCY_HZ / 1000U,
  FADE_DOWN_SAMPLES = APP_FADE_DOWN_MS * APP_PWM_FREQUENCY_HZ / 1000U,
  ALARM_HALF_SAMPLES = APP_ALARM_HALF_PERIOD_MS * APP_PWM_FREQUENCY_HZ / 1000U,
  ALARM_SAMPLES = 2U * ALARM_HALF_SAMPLES * APP_ALARM_FLASH_COUNT
};

extern uint32_t fade_up[FADE_UP_SAMPLES];
extern uint32_t fade_down[FADE_DOWN_SAMPLES];
extern uint32_t alarm_flash[ALARM_SAMPLES];

/** 在 SRAM 中生成渐亮、渐暗和报警查找表，并检查所有 CCR1 边界。 */
bool pwm_waveform_init(void);

#endif
