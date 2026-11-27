/**
  ******************************************************************************
  * file           : main.c
  * brief          : Main program body
  *                  Calls target system initialization then loop in main.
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
/* Includes ------------------------------------------------------------------*/
#include "app_timer_toggle.h"
#include "main.h"

/* Private typedef -----------------------------------------------------------*/
/* Private define ------------------------------------------------------------*/
/* Private macro -------------------------------------------------------------*/
/* Private variables ---------------------------------------------------------*/
/* Private functions prototype -----------------------------------------------*/

/**
  * brief:  The application entry point.
  * retval: none but we specify int to comply with C99 standard
  */
/**
 * @brief 初始化系统并启动 TIM6 测评，随后在主循环用 WFI 等待中断；LED 由更新回调翻转。
 * @retval -1 系统初始化或 TIM6 启动失败；正常运行时不返回。
 */
int main(void)
{
  /** System Init: this code placed in targets folder initializes your system.
    * It calls the initialization (and sets the initial configuration) of the peripherals.
    * You can use STM32CubeMX to generate and call this code or not in this project.
    * It also contains the HAL initialization and the initial clock configuration.
    */
  if (mx_system_init() != SYSTEM_OK)
  {
    return (-1);
  }
  else
  {
    /*
      * You can start your application code here
      */
    if (App_TimerToggle_Init() != SYSTEM_OK)
    {
      return (-1);
    }

    while (1)
    {
      /*
       * TIM6 的更新中断会唤醒 Cortex-M33，并在回调中翻转 PA5。
       * 主循环没有前台任务，因此用 WFI 等待中断，避免空循环持续占用 CPU。
       */
      __WFI();
    }
  }
} /* end main */
