#include "app_low_power_demo.h"

#include <stdio.h>

#include "mx_basic_stdio_app.h"
#include "mx_gpio_default.h"
#include "mx_rcc.h"

#define STOP_DELAY_MS 3000U

/* 回调写、前台读：标志只记本轮是否见过按键边沿，计数则自初始化起一直累加。 */
static volatile uint8_t g_WakeupKeyPressed;
static volatile uint32_t g_WakeupCount;

/**
 * @brief 在 EXTI 中断中记录 PC13 上升沿，供前台判断本轮是否观察到按键事件。
 * @param[in] hexti HAL 传入的 EXTI 句柄，只接受本板上与 PC13 相连的 EXTI13。
 * @param[in] trigger HAL 根据中断标志识别的触发沿，仅上升沿会更新标志和累计计数。
 */
static void App_LowPowerDemo_Exti13Callback(hal_exti_handle_t *hexti, hal_exti_trigger_t trigger)
{
  /* PC13 的 EXTI13 配置为上升沿；它表示低到高，不一定是按下的瞬间。本回调仅记录事件。
   * 倒计时期间的边沿、按键抖动也可能增加计数，不能把 count 当作按键次数或 STOP1 次数。 */
  if ((hexti == mx_gpio_default_exti13_gethandle()) && (trigger == HAL_EXTI_TRIGGER_RISING))
  {
    g_WakeupKeyPressed = 1U;
    g_WakeupCount++;
  }
}

/**
 * @brief 依次点亮、熄灭 PA5，让观察者分辨入睡前的慢闪与唤醒后的快闪。
 * @param[in] count 完整亮灭的组数；0 表示不操作 LED。
 * @param[in] interval_ms 每次点亮或熄灭后保持的时间，单位为毫秒。
 */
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

/**
 * @brief 将 HAL 报告的上一次系统电源模式转换为串口可读的名称。
 * @param[in] mode 从 PWR 读出的模式，而非本轮请求进入的模式。
 * @return 指向只读字符串的指针；STOP0、STOP1 和 STANDBY 使用各自名称，其他值显示为 RUN/UNKNOWN。
 */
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

/**
 * @brief 初始化测评串口，清零按键边沿累计计数，并向 EXTI13 注册回调。
 * @retval SYSTEM_OK 串口和按键回调均已就绪。
 * @retval SYSTEM_PERIPHERAL_ERROR 串口初始化或 EXTI13 回调注册失败。
 */
system_status_t App_LowPowerDemo_Init(void)
{
  /* 日志走 USART2（115200、8-N-1）；EXTI13 已由生成代码初始化，这里只给其句柄绑定回调。 */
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

/**
 * @brief 在前台执行一轮 STOP1 测评：倒计时、请求休眠、恢复时钟并报告模式与按键记录。
 * @note 时钟恢复失败时只报告错误并结束本轮，不输出正常唤醒结果，也不执行快闪。
 */
void App_LowPowerDemo_Process(void)
{
  /* 入睡前：PA5 慢闪 3 组，每组亮、灭各 200 ms，最后保持熄灭。
   * “3000 ms”只指打印后的倒计时；随后保留原测评的 100 ms 串口收尾时间。 */
  blink_led(3U, 200U);
  printf("[LOW_POWER] Enter STOP1 after %lu ms...\r\n", (unsigned long)STOP_DELAY_MS);
  HAL_Delay(STOP_DELAY_MS);
  HAL_Delay(100U);

  /* 先清上轮的 PWR 模式标志，再暂停 SysTick 中断，避免周期 tick 干扰本次 WFI。 */
  HAL_PWR_CleanPreviousSystemPowerMode();
  HAL_SuspendTick();
  /* PRIMASK 暂缓执行中断处理程序，并未关闭 NVIC 中的 EXTI13。若按键恰在清标志与 WFI 之间
   * 到来，其中断会保持 pending（待处理），使 WFI 不再等待；若在睡眠时到来，则能唤醒 CPU。
   * 这样不会出现“回调刚执行完，程序才睡下去，还要再按一次”的窗口。 */
  __disable_irq();
  g_WakeupKeyPressed = 0U;
  HAL_PWR_EnterStopMode(HAL_PWR_LOW_PWR_MODE_WFI, HAL_PWR_STOP1_MODE);
  /* WFI 返回后先放行待处理的回调，再恢复 HAL 时间基准，供下面 RCC 等待时钟稳定时判断超时。 */
  __enable_irq();
  HAL_ResumeTick();

  /* 退出 STOP1 不等于恢复了原主频。重新配置 HSE/PSI 到 144 MHz，再打印结果、按正常节拍闪灯。 */
  if (mx_rcc_init() != SYSTEM_OK)
  {
    printf("[LOW_POWER] RCC restore failed after STOP1.\r\n");
    return;
  }

  /* mode 来自本轮的 PWR 硬件标志；key_flag=1 只表示清标志后观察到了按键边沿，并不证明
   * 按键是唯一唤醒源。末尾快闪 6 组（亮灭各 80 ms）表明前台继续运行；这些都不是电流测量。 */
  hal_pwr_system_mode_t previous_mode = HAL_PWR_GetPreviousSystemPowerMode();
  HAL_PWR_CleanPreviousSystemPowerMode();
  printf("[LOW_POWER] Wakeup from %s, count=%lu, key_flag=%u.\r\n",
         mode_name(previous_mode), (unsigned long)g_WakeupCount, (unsigned int)g_WakeupKeyPressed);
  g_WakeupKeyPressed = 0U;
  blink_led(6U, 80U);
}
