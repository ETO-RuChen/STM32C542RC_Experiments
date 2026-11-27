#include "app_low_power_demo.h"

#include <stdio.h>

#include "mx_basic_stdio_app.h"
#include "mx_gpio_default.h"
#include "mx_rcc.h"

#define STOP_DELAY_MS 3000U

static volatile uint8_t g_WakeupKeyPressed;
static volatile uint32_t g_WakeupCount;

static void App_LowPowerDemo_Exti13Callback(hal_exti_handle_t *hexti, hal_exti_trigger_t trigger)
{
  if ((hexti == mx_gpio_default_exti13_gethandle()) && (trigger == HAL_EXTI_TRIGGER_RISING))
  {
    g_WakeupKeyPressed = 1U;
    g_WakeupCount++;
  }
}

static void blink_led(uint32_t count, uint32_t interval_ms)
{
  for (uint32_t blink = 0U; blink < count; ++blink)
  {
    HAL_GPIO_WritePin(PA5_PORT, PA5_PIN, PA5_ACTIVE_STATE);
    HAL_Delay(interval_ms);
    HAL_GPIO_WritePin(PA5_PORT, PA5_PIN, PA5_INACTIVE_STATE);
    HAL_Delay(interval_ms);
  }
}

static const char *mode_name(hal_pwr_system_mode_t mode)
{
  switch (mode)
  {
    case HAL_PWR_SYSTEM_STOP0_MODE:   return "STOP0";
    case HAL_PWR_SYSTEM_STOP1_MODE:   return "STOP1";
    case HAL_PWR_SYSTEM_STANDBY_MODE: return "STANDBY";
    default:                          return "RUN/UNKNOWN";
  }
}

system_status_t App_LowPowerDemo_Init(void)
{
  if (mx_basic_stdio_init() != SYSTEM_OK)
  {
    return SYSTEM_PERIPHERAL_ERROR;
  }

  g_WakeupCount = 0U;
  if (HAL_EXTI_RegisterTriggerCallback(mx_gpio_default_exti13_gethandle(),
                                       App_LowPowerDemo_Exti13Callback) != HAL_OK)
  {
    return SYSTEM_PERIPHERAL_ERROR;
  }

  printf("\r\n[LOW_POWER] STOP1 wakeup demo start.\r\n");
  printf("[LOW_POWER] PC13 EXTI13 rising edge wakes MCU, PA5 shows status.\r\n");
  return SYSTEM_OK;
}

void App_LowPowerDemo_Process(void)
{
  blink_led(3U, 200U);
  printf("[LOW_POWER] Enter STOP1 after %lu ms...\r\n", (unsigned long)STOP_DELAY_MS);
  HAL_Delay(STOP_DELAY_MS);
  HAL_Delay(100U);

  HAL_PWR_CleanPreviousSystemPowerMode();
  HAL_SuspendTick();
  __disable_irq();
  g_WakeupKeyPressed = 0U;
  HAL_PWR_EnterStopMode(HAL_PWR_LOW_PWR_MODE_WFI, HAL_PWR_STOP1_MODE);
  __enable_irq();
  HAL_ResumeTick();

  if (mx_rcc_init() != SYSTEM_OK)
  {
    printf("[LOW_POWER] RCC restore failed after STOP1.\r\n");
    return;
  }

  hal_pwr_system_mode_t previous_mode = HAL_PWR_GetPreviousSystemPowerMode();
  HAL_PWR_CleanPreviousSystemPowerMode();
  printf("[LOW_POWER] Wakeup from %s, count=%lu, key_flag=%u.\r\n",
         mode_name(previous_mode), (unsigned long)g_WakeupCount, (unsigned int)g_WakeupKeyPressed);
  g_WakeupKeyPressed = 0U;
  blink_led(6U, 80U);
}
