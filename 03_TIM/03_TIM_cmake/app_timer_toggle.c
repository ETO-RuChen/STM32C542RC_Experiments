#include "app_timer_toggle.h"

#include "mx_gpio_default.h"
#include "mx_tim6.h"

/* 调试器观察点：每处理一次 TIM6 更新就加 1，数的是翻转次数，不是完整亮灭周期数。 */
static volatile uint32_t g_Tim6UpdateCount;

/**
 * @brief 清零更新计数，启动已配置好的 TIM6 及其更新中断。
 * @retval SYSTEM_OK TIM6 已启动，可以开始观察 LED 和更新计数。
 * @retval SYSTEM_PERIPHERAL_ERROR HAL 未能启动 TIM6 更新中断。
 */
system_status_t App_TimerToggle_Init(void)
{
  /*
   * CubeMX2 已把 TIM6 内核时钟设为 144 MHz。预分频器 PSC=1439，即每 1440 个时钟计一次数；
   * 计数器从 0 数到 ARR=49999（0xC34F），共 50000 次才更新：
   * 144000000 / (1439 + 1) / (49999 + 1) = 2 Hz，理论上每 0.5 s 更新一次。
   * 这里只通过生成的 getter 取得同一个 TIM6 句柄，开启计数和更新中断，不重复配置定时器。
   */
  g_Tim6UpdateCount = 0U;
  return (HAL_TIM_Start_IT(mx_tim6_gethandle()) == HAL_OK) ? SYSTEM_OK : SYSTEM_PERIPHERAL_ERROR;
}

/**
 * @brief 在定时器更新中断中，仅为 TIM6 累加一次计数并翻转 PA5。
 * @param[in] htim HAL 传入的定时器句柄，用于判断更新事件是否来自 TIM6。
 */
void HAL_TIM_UpdateCallback(hal_tim_handle_t *htim)
{
  /* main 在 WFI（等待中断）时 TIM6 仍计数。更新事件经 TIM6_IRQHandler → HAL → 本回调；
   * 即使其他中断也能唤醒 CPU，只有 TIM6 的更新才应翻转 PA5。相邻边沿间隔约 0.5 s，亮灭一轮约 1 s。 */
  if (htim == mx_tim6_gethandle())
  {
    g_Tim6UpdateCount++;
    HAL_GPIO_TogglePin(PA5_PORT, PA5_PIN);
  }
}
