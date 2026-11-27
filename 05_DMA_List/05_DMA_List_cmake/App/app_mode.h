#ifndef APP_MODE_H
#define APP_MODE_H

/** DMA 硬件图的两种目标模式，同时用作 branch_words[] 的下标。
 * 切换的实质是改两个出口（N6、A2）各自的后继节点，不是重启外设或中止
 * 正在搬运的波形。复位后默认请求 NORMAL，按键在这两个目标间交替选择。 */
typedef enum
{
  APP_MODE_NORMAL = 0, /**< 正常呼吸灯环：N1 -> ... -> N6。 */
  APP_MODE_ALARM = 1  /**< 报警闪烁环：A1 -> A2。 */
} app_mode_t;

#endif
