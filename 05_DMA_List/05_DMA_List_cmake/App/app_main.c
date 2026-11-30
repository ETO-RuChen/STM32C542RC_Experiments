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

/** 调试器观察应用状态的入口；复位清零后 desired_mode 的初值对应正常呼吸模式。 */
volatile app_diagnostics_t g_app_diagnostics;
/** 每次 EXTI 上升沿分别累计原始、接受和丢弃次数，便于实按 B1 时检查抖动。 */
volatile bsp_button_diagnostics_t g_button_diagnostics;

/**
 * @brief 在 EXTI13 中断中对 B1 按下边沿消抖，通过后提交正常环或报警环的切换请求。
 * @param[in] hexti HAL 传入的 EXTI13 句柄；本回调只绑定这一条线，无需再读取句柄。
 * @param[in] trigger HAL 报告的边沿。此项目只在 EXTI13 启用上升沿，即 B1 按下方向。
 */
static void button_trigger(hal_exti_handle_t *hexti, hal_exti_trigger_t trigger)
{
  /* HAL 的回调签名包含句柄和边沿。PC13 及触发方向已在 mx_gpio_default_init() 选定。 */
  (void)hexti;
  (void)trigger;

  /* TIM6 用单脉冲模式计时，数满 40 ms 后硬件自动把计数使能位 CEN 清零。
   * 先记下边沿到来时的 CEN，再停表、把 CNT 归零并开表。归零是为了让最近一次
   * 边沿重新获得完整的 40 ms；若等到开表之后才读 CEN，每次都会读到 1。 */
  uint32_t debouncing = LL_TIM_IsEnabledCounter(TIM6);
  LL_TIM_DisableCounter(TIM6);
  LL_TIM_SetCounter(TIM6, 0U);
  LL_TIM_EnableCounter(TIM6);
  ++g_button_diagnostics.raw_edges;
  ++g_button_diagnostics.debounce_restarts;

  if (debouncing != 0U)
  {
    /* 假设在 0 ms 接受了按下，5 ms 又收到一次触点抖动。旧 CEN 仍为 1，
     * 这次只累计丢弃数；上面已经从 5 ms 重新计时，约到 45 ms 才能接受下一次。 */
    ++g_button_diagnostics.rejected_edges;
    return;
  }

  ++g_button_diagnostics.accepted_events;
  /* 按键按“上一次请求的目标”翻转。比如渐亮时按 B1，下面先记下报警请求，DMA
   * 仍可继续当前正常节点。等它按新出口进入 A1，串口才会出现 [ALARM] Active。 */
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
 * @brief DMA 链表启动后接入 B1 中断。TIM6 单脉冲和 PC13 上升沿已由 CubeMX2 初始化。
 */
static void start_button(void)
{
  /* mx_gpio_default_init() 已选择 PC13、上升沿，并启用 NVIC 的 EXTI13 入口。
   * 此处先登记要执行的函数，再清掉启动期间累积的边沿，最后放开 EXTI 线路的中断屏蔽。
   * 从此 PC13 的有效边沿经 EXTI13_IRQHandler() → HAL_EXTI_IRQHandler() 到达 button_trigger()。 */
  hal_exti_handle_t *hexti = mx_gpio_default_exti13_gethandle();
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
  /* TIM2 从 0 数到 ARR，分频数是 PSC+1。默认 144 MHz / (143+1) / (999+1)
   * 得 1 kHz，DMA 在波形节点每 1 ms 取一个样本，1000 个样本对应 1 s。
   * 下面读取实际时钟和寄存器，与 app_config.h 中生成波形用的设计值逐项比较。 */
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

  /* DSB 等待先前的显式内存访问完成；WFI 让内核睡到下一个中断。
   * 外设时钟继续工作，TIM2、USART2 和 DMA 可在这段时间独立推进链表。 */
  for (;;)
  {
    __DSB();
    __WFI();
  }
}
