#include "app_timer_toggle.h"

#include "mx_gpio_default.h"
#include "mx_tim6.h"

static volatile uint32_t g_Tim6UpdateCount;

system_status_t App_TimerToggle_Init(void)
{
  g_Tim6UpdateCount = 0U;
  return (HAL_TIM_Start_IT(mx_tim6_gethandle()) == HAL_OK) ? SYSTEM_OK : SYSTEM_PERIPHERAL_ERROR;
}

void HAL_TIM_UpdateCallback(hal_tim_handle_t *htim)
{
  if (htim == mx_tim6_gethandle())
  {
    g_Tim6UpdateCount++;
    HAL_GPIO_TogglePin(PA5_PORT, PA5_PIN);
  }
}
