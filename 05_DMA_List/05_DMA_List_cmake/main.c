/**
  ******************************************************************************
  * @file main.c
  * @brief 复位后的 C 入口，将 CubeMX2 的硬件初始化接到手写灯效程序。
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
#include "main.h"
#include "app_main.h"

/**
 * @brief 启动代码准备好栈、静态数据和 C 运行环境后调用本函数。
 * @note mx_system_init() 准备时钟、GPIO、USART2 和定时器。此时 DMA 尚未搬运数据。
 *       初始化成功后，app_run() 才创建灯效链表、接入按键并进入中断等待。
 * @return 应用一直在单片机上运行；初始化失败时 app_system_fault() 会记录原因并停机。
 */
int main(void)
{
  /* mx_system_init() 的定义在 generated/hal/mx_system.c。调试启动问题时可从这里
   * 单步进入各外设的初始化；只想跟随灯效逻辑时，从下面的 app_run() 继续读。 */
  system_status_t system_status = mx_system_init();
  if (system_status != SYSTEM_OK)
  {
    app_system_fault((uint32_t)system_status);
  }
  app_run();
}
