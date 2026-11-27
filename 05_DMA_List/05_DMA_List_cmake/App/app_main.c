/**
 * @file app_main.c
 * @brief DMA 链表应用的顶层流程、按键消抖和模式切换入口。
 */
#include "app_main.h"
#include "app_config.h"
#include "dma_graph.h"
#include "mx_gpio_default.h"
#include "mx_tim2.h"
#include "stm32c5xx_ll_tim.h"

volatile app_diagnostics_t g_app_diagnostics;
volatile bsp_button_diagnostics_t g_button_diagnostics;
static const hal_exti_trigger_t button_edge = APP_BUTTON_ACTIVE_HIGH
    ? HAL_EXTI_TRIGGER_RISING : HAL_EXTI_TRIGGER_FALLING;

static void button_trigger(hal_exti_handle_t *hexti, hal_exti_trigger_t trigger)
{
  (void)hexti;
  if (((uint32_t)trigger & (uint32_t)button_edge) == 0U)
  {
    return;
  }

  uint32_t debouncing = LL_TIM_IsEnabledCounter(TIM6);
  LL_TIM_DisableCounter(TIM6);
  LL_TIM_SetCounter(TIM6, 0U);
  LL_TIM_ClearFlag_UPDATE(TIM6);
  LL_TIM_EnableCounter(TIM6);
  ++g_button_diagnostics.raw_edges;
  ++g_button_diagnostics.debounce_restarts;

  if (debouncing != 0U)
  {
    ++g_button_diagnostics.rejected_edges;
    return;
  }

  ++g_button_diagnostics.accepted_events;
  /* EXTI13 只提交两个 SRAM link word，不停止或重建 DMA。 */
  app_mode_t mode = (g_app_diagnostics.desired_mode == APP_MODE_NORMAL)
                    ? APP_MODE_ALARM : APP_MODE_NORMAL;
  if (!dma_graph_request_mode(mode))
  {
    app_fault(APP_FAULT_ILLEGAL_RELINK, (uint32_t)mode);
  }
  g_app_diagnostics.desired_mode = mode;
  ++g_app_diagnostics.button_events;
}

static void start_button(void)
{
  const uint32_t clock_hz = HAL_RCC_TIM_GetKernelClkFreq(TIM6);
  const uint32_t divider = clock_hz / APP_DEBOUNCE_TIMER_HZ;
  if ((clock_hz % APP_DEBOUNCE_TIMER_HZ != 0U) || (divider == 0U) || (divider > 65536U))
  {
    app_fault(APP_FAULT_BUTTON_START, HAL_ERROR);
  }
  HAL_RCC_TIM6_EnableClock();
  HAL_RCC_TIM6_Reset();
  HAL_CORTEX_NVIC_DisableIRQ(TIM6_IRQn);
  LL_TIM_SetPrescaler(TIM6, divider - 1U);
  LL_TIM_SetAutoReload(TIM6, APP_BUTTON_DEBOUNCE_MS * APP_DEBOUNCE_TIMER_HZ / 1000U - 1U);
  LL_TIM_EnableOnePulseMode(TIM6);
  LL_TIM_GenerateEvent_UPDATE(TIM6);
  LL_TIM_ClearFlag_UPDATE(TIM6);

  hal_exti_handle_t *hexti = mx_gpio_default_exti13_gethandle();
  hal_exti_config_t config;
  HAL_EXTI_GetConfig(hexti, &config);
  config.trigger = button_edge;
  app_check_status(HAL_EXTI_SetConfig(hexti, &config), APP_FAULT_BUTTON_START);
  app_check_status(HAL_EXTI_RegisterTriggerCallback(hexti, button_trigger), APP_FAULT_BUTTON_START);
  HAL_EXTI_ClearPending(hexti, HAL_EXTI_TRIGGER_RISING_FALLING);
  app_check_status(HAL_EXTI_Enable(hexti, HAL_EXTI_MODE_INTERRUPT), APP_FAULT_BUTTON_START);
}

_Noreturn void app_run(void)
{
  /* 确认 CubeMX2 生成的时钟和 PWM 参数仍符合 DMA 样本的时间基准。 */
  g_app_diagnostics.tim_kernel_hz = HAL_TIM_GetClockFreq(mx_tim2_gethandle());
  if ((g_app_diagnostics.tim_kernel_hz != APP_TIM_KERNEL_HZ)
      || (TIM2->PSC != APP_PWM_PRESCALER)
      || (TIM2->ARR != APP_PWM_PERIOD_COUNTS - 1U))
  {
    app_fault(APP_FAULT_PWM_CONFIGURATION, g_app_diagnostics.tim_kernel_hz);
  }

  dma_graph_build();
  dma_graph_start();
  start_button();
  g_app_diagnostics.ready = 1U;
  HAL_SuspendTick();
  SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk;

  for (;;)
  {
    __DSB();
    __WFI();
  }
}
