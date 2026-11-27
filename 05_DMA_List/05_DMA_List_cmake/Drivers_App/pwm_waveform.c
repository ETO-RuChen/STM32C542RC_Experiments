#include "pwm_waveform.h"

/* LUT 必须在 DMA 可访问的 SRAM 中，不能声明为 const 后落到 Flash。 */
uint32_t fade_up[FADE_UP_SAMPLES];
uint32_t fade_down[FADE_DOWN_SAMPLES];
uint32_t alarm_flash[ALARM_SAMPLES];

_Static_assert(FADE_UP_SAMPLES > 1U && FADE_DOWN_SAMPLES > 1U, "Fade needs at least two samples");
_Static_assert(sizeof(fade_up) <= 65535U && sizeof(fade_down) <= 65535U, "DMA block size overflow");
_Static_assert(ALARM_SAMPLES > 0U && sizeof(alarm_flash) <= 65535U, "Invalid alarm block");

bool pwm_waveform_init(void)
{
  const uint32_t peak = APP_PWM_PERIOD_COUNTS - 1U;
  /* 整数插值同时保证第一个/最后一个样本精确落在目标端点。 */
  for (uint32_t sample = 0; sample < FADE_UP_SAMPLES; ++sample)
  {
    fade_up[sample] = sample * peak / (FADE_UP_SAMPLES - 1U);
    if (fade_up[sample] > peak) { return false; }
  }
  for (uint32_t sample = 0; sample < FADE_DOWN_SAMPLES; ++sample)
  {
    fade_down[sample] = peak - sample * peak / (FADE_DOWN_SAMPLES - 1U);
    if (fade_down[sample] > peak) { return false; }
  }
  for (uint32_t sample = 0; sample < ALARM_SAMPLES; ++sample)
  {
    alarm_flash[sample] = ((sample / ALARM_HALF_SAMPLES) % 2U == 0U) ? peak : 0U;
  }
  return true;
}
