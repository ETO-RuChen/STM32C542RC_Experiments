/**
 * @file app_main.c
 * @brief DMA 链表应用的顶层流程、按键消抖和模式切换入口。
 *
 * 从 app_run() 开始读：main 已完成 CubeMX2 的系统初始化，这里只建链一次、
 * 启动外设，再让 CPU 睡眠。想看按 B1 后发生什么，接着读 button_trigger()。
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

/**
 * @brief 在 EXTI13 中断中对 B1 按下边沿消抖，通过后提交正常环或报警环的切换请求。
 * @param[in] hexti HAL 传入的 EXTI13 句柄；本回调只绑定这一条线，无需再读取句柄。
 * @param[in] trigger HAL 报告的边沿标志；只有包含按下边沿时才重启 TIM6 消抖窗口。
 */
static void button_trigger(hal_exti_handle_t *hexti, hal_exti_trigger_t trigger)
{
  /* 此回调只注册在 PC13 的 EXTI13。HAL 报告的边沿可以含多个标志，
   * 只处理代表按下的一侧；释放不应把模式再切回去。 */
  (void)hexti;
  if (((uint32_t)trigger & (uint32_t)button_edge) == 0U)
  {
    return;
  }

  /* 先读 CEN，再重启计时。单脉冲到期会自动清 CEN，因此旧值为 0
   * 表示之前没有计时或窗口已过：本次立即接受，不必等满 40 ms。
   * 旧值为 1 则丢弃本次边沿，但仍从此刻再计 40 ms，避免连续抖动
   * 刚好跨过第一个窗口又被当成第二次按下。这里不依赖 HAL_GetTick()。 */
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
  /* 中断里只提交两个 SRAM 后继链接字，不停止 DMA。desired_mode 记录
   * 最近一次成功请求；灯效实际改变要等 DMA 走到当前环的出口。 */
  app_mode_t mode = (g_app_diagnostics.desired_mode == APP_MODE_NORMAL)
                    ? APP_MODE_ALARM : APP_MODE_NORMAL;
  if (!dma_graph_request_mode(mode))
  {
    app_fault(APP_FAULT_ILLEGAL_RELINK, (uint32_t)mode);
  }
  g_app_diagnostics.desired_mode = mode;
  ++g_app_diagnostics.button_events;
}

/**
 * @brief 将 TIM6 配为 40 ms 单脉冲计时器，并为 B1 使能 EXTI13 按键回调。
 * @note 请在 DMA 链表启动后调用。时钟不能正确分频或 EXTI 设置失败时进入故障等待。
 */
static void start_button(void)
{
  /* PSC 存放“分频数减一”。只有能整除且结果装得进 16 位 PSC，
   * TIM6 的一个计数才确实是 1 / 10 kHz = 0.1 ms。 */
  const uint32_t clock_hz = HAL_RCC_TIM_GetKernelClkFreq(TIM6);
  const uint32_t divider = clock_hz / APP_DEBOUNCE_TIMER_HZ;
  if ((clock_hz % APP_DEBOUNCE_TIMER_HZ != 0U) || (divider == 0U) || (divider > 65536U))
  {
    app_fault(APP_FAULT_BUTTON_START, HAL_ERROR);
  }
  HAL_RCC_TIM6_EnableClock();
  HAL_RCC_TIM6_Reset();
  HAL_CORTEX_NVIC_DisableIRQ(TIM6_IRQn);
  /* 40 ms 共 400 个计数；从 0 数到 ARR=399。强制一次更新以装入分频值，
   * 清掉这次更新的标志后等待按键启动。到期只需硬件停表，不用 IRQ 唤醒 CPU。 */
  LL_TIM_SetPrescaler(TIM6, divider - 1U);
  LL_TIM_SetAutoReload(TIM6, APP_BUTTON_DEBOUNCE_MS * APP_DEBOUNCE_TIMER_HZ / 1000U - 1U);
  LL_TIM_EnableOnePulseMode(TIM6);
  LL_TIM_GenerateEvent_UPDATE(TIM6);
  LL_TIM_ClearFlag_UPDATE(TIM6);

  /* 复用 CubeMX2 配好的 GPIOC/EXTI13 路由和 NVIC，只调整有效边沿。
   * 先注册回调并清除旧挂起标志，最后才允许新的边沿通知应用。 */
  hal_exti_handle_t *hexti = mx_gpio_default_exti13_gethandle();
  hal_exti_config_t config;
  HAL_EXTI_GetConfig(hexti, &config);
  config.trigger = button_edge;
  app_check_status(HAL_EXTI_SetConfig(hexti, &config), APP_FAULT_BUTTON_START);
  app_check_status(HAL_EXTI_RegisterTriggerCallback(hexti, button_trigger), APP_FAULT_BUTTON_START);
  HAL_EXTI_ClearPending(hexti, HAL_EXTI_TRIGGER_RISING_FALLING);
  app_check_status(HAL_EXTI_Enable(hexti, HAL_EXTI_MODE_INTERRUPT), APP_FAULT_BUTTON_START);
}

/**
 * @brief 核对 TIM2 的采样节拍，建好并启动 DMA 链表及按键，然后让 CPU 等待中断。
 * @note 不返回。正常时由 DMA 执行灯效和串口日志；检测到启动错误时进入故障等待。
 */
_Noreturn void app_run(void)
{
  /* DMA 按 TIM2 更新请求取样，不按 CPU 指令计时。若时钟、PSC 或 ARR
   * 与设计不同，灯可能仍会亮，但用波形长度推算的秒数就不可信。 */
  g_app_diagnostics.tim_kernel_hz = HAL_TIM_GetClockFreq(mx_tim2_gethandle());
  if ((g_app_diagnostics.tim_kernel_hz != APP_TIM_KERNEL_HZ)
      || (TIM2->PSC != APP_PWM_PRESCALER)
      || (TIM2->ARR != APP_PWM_PERIOD_COUNTS - 1U))
  {
    app_fault(APP_FAULT_PWM_CONFIGURATION, g_app_diagnostics.tim_kernel_hz);
  }

  /* 先写好八个节点再启动 DMA；最后才开按键，避免它修改尚未建好的环。 */
  dma_graph_build();
  dma_graph_start();
  start_button();
  g_app_diagnostics.ready = 1U;
  /* 启动串口时的超时等待已结束，不再需要毫秒中断。暂停 SysTick 中断，
   * 并清掉可能已经挂起的那一次；这不会关闭 TIM2 的 PWM 或 DMA 请求。 */
  HAL_SuspendTick();
  SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk;

  /* WFI 让内核等待中断，不是整片进入 Stop 模式。稳态下 PWM、串口日志
   * 都由链表自行驱动；按键中断处理完回到这里，CPU 不轮询 DMA 节点。 */
  for (;;)
  {
    __DSB();
    __WFI();
  }
}
