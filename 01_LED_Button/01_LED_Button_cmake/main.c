/**
  ******************************************************************************
  * file           : main.c
  * brief          : 主程序入口。
  *                  完成系统初始化后进入应用主循环。
  ******************************************************************************
  *
  * Copyright (c) 2025 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* 头文件 --------------------------------------------------------------------*/
#include "main.h"

#include "mx_led.h"
#include "mx_button.h"
/* 私有类型定义 --------------------------------------------------------------*/
/* 私有宏定义 ----------------------------------------------------------------*/
#define APP_TASK_PERIOD_MS       10u
#define BUTTON_DEBOUNCE_TIME_MS  30u
#define LED_BLINK_NORMAL_MS      500u
#define LED_BLINK_PRESSED_MS     100u
/* 私有宏 --------------------------------------------------------------------*/
/* 私有变量 ------------------------------------------------------------------*/
/* 私有函数声明 --------------------------------------------------------------*/
static button_state_t app_button_get_debounced_state(button_t *button);

/**
  * @brief  应用程序入口。
  * @retval 按 C99 标准返回 int，正常运行时不会退出。
  */
int main(void)
{
  /** 系统初始化：
    * 该函数由 CubeMX2 生成，负责 HAL、时钟和 GPIO 等基础外设初始化。
    */
  if (mx_system_init() != SYSTEM_OK)
  {
    return (-1);
  }
  else
  {
    /* 从这里读实验：B1（PC13）是输入，板载 LED（PA5）是输出。
     * 引脚和有效电平已配置好；下面用 BUTTON_0 和 LED_0 操作它们。 */
    button_t *button = mx_button_0_getobject();
    uint32_t blink_elapsed_ms = 0u;

    if (button_init(button, BUTTON_0) != BUTTON_OK)
    {
      return (-1);
    }

    led_off(LED_0);

    while (1)
    {
      /* 按住才快闪，不是每按一次切换模式。松手后也需通过去抖才恢复慢闪。 */
      const button_state_t button_state = app_button_get_debounced_state(button);
      const uint32_t interval_ms =
        (button_state == BUTTON_PRESSED) ? LED_BLINK_PRESSED_MS : LED_BLINK_NORMAL_MS;

      /* 每轮按 10 ms 记账。松开时每 50 轮翻转一次，按住时每 10 轮翻转一次；
       * 从亮到灭再到亮要翻转两次，所以名义周期分别是 1 s 和 200 ms。
       * 只在翻转时清零：按住后若此前已累计到快闪阈值，本轮就会翻转。 */
      blink_elapsed_ms += APP_TASK_PERIOD_MS;
      if (blink_elapsed_ms >= interval_ms)
      {
        led_toggle(LED_0);
        blink_elapsed_ms = 0u;
      }
      HAL_Delay(APP_TASK_PERIOD_MS);
    }
  }
} /* end main */

/**
  * @brief 通过生成的 Button part driver 读取 BUTTON_0，并做软件去抖。
  * @param button 由 mx_button_0_getobject() 获取的按键对象。
  * @retval 去抖后的稳定按键状态。
  * @note 以首次读到「按下」为第 0 轮：先清零；接下来的 3 轮仍按下，计数才依次到
  *       10、20、30 ms。再过一轮才进入最后的 else，把稳定状态改为按下。因此按照
  *       名义 10 ms 的节拍，要在首次检出变化后约 40 ms 才确认，不是正好 30 ms。
  *       期间只要采样翻转就从零重算；松手用同一规则。实际间隔还包括延时和循环开销。
  */
static button_state_t app_button_get_debounced_state(button_t *button)
{
  static button_state_t stable_state = BUTTON_UNPRESSED;
  static button_state_t last_sample = BUTTON_UNPRESSED;
  static uint32_t stable_time_ms = 0u;

  const button_state_t sample = button_get_state(button);

  if (sample != last_sample)
  {
    last_sample = sample;
    stable_time_ms = 0u;
  }
  else if (stable_time_ms < BUTTON_DEBOUNCE_TIME_MS)
  {
    stable_time_ms += APP_TASK_PERIOD_MS;
  }
  else
  {
    stable_state = sample;
  }

  return stable_state;
}
