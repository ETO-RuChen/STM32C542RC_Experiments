#include "pwm_waveform.h"

/* LUT 即查找表：CPU 在启动时把三个数组填好，此后 DMA 读取这些 SRAM
 * 地址就能驱动灯效，CPU 不需要每隔 1 ms 醒来重新计算亮度。 */
uint32_t fade_up[FADE_UP_SAMPLES];
uint32_t fade_down[FADE_DOWN_SAMPLES];
uint32_t alarm_flash[ALARM_SAMPLES];

/* 线性插值的分母是“点数减一”；一个 DMA 节点的块长字段只有 16 位，
 * 限制的是字节数而不是样本数。在编译期拦住装不下的表。 */
_Static_assert(FADE_UP_SAMPLES > 1U && FADE_DOWN_SAMPLES > 1U, "Fade needs at least two samples");
_Static_assert(sizeof(fade_up) <= 65535U && sizeof(fade_down) <= 65535U, "DMA block size overflow");
_Static_assert(ALARM_SAMPLES > 0U && sizeof(alarm_flash) <= 65535U, "Invalid alarm block");

/**
 * @brief 在 SRAM 中填充 N2 渐亮、N4 渐暗及 A2 报警三段波形的 TIM2 比较值。
 * @retval true 三张查找表均已生成，可以交给 DMA 节点读取。
 * @retval false 渐亮或渐暗样本超出允许的 CCR1 上限，不能启动这组波形。
 */
bool pwm_waveform_init(void)
{
  const uint32_t peak = APP_PWM_PERIOD_COUNTS - 1U;
  /* N 个点之间只有 N-1 段，故用 sample/(N-1) 而不是 sample/N。
   * 先乘再整除，从 0 逐步走到 peak；默认 ARR=999，首尾 CCR1 恰为 0 和 999。 */
  for (uint32_t sample = 0; sample < FADE_UP_SAMPLES; ++sample)
  {
    fade_up[sample] = sample * peak / (FADE_UP_SAMPLES - 1U);
    if (fade_up[sample] > peak) { return false; }
  }
  /* 从同一峰值减去逐步增大的插值，最后一个样本正好回到 0。
   * 渐暗使用自己的点数，所以它的时长可以与渐亮不同。 */
  for (uint32_t sample = 0; sample < FADE_DOWN_SAMPLES; ++sample)
  {
    fade_down[sample] = peak - sample * peak / (FADE_DOWN_SAMPLES - 1U);
    if (fade_down[sample] > peak) { return false; }
  }
  /* 整除先得到半周期编号：0、2、4、6 这四段亮，1、3、5、7 这四段灭。
   * 默认各段 75 个样本，因此 A2 本身约 600 ms，不包括 A1 的串口日志。 */
  for (uint32_t sample = 0; sample < ALARM_SAMPLES; ++sample)
  {
    alarm_flash[sample] = ((sample / ALARM_HALF_SAMPLES) % 2U == 0U) ? peak : 0U;
  }
  return true;
}
