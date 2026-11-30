/**
 * @file app_mode.h
 * @brief B1 按键与 DMA 节点共用的灯效模式，供两端使用同一组取值。
 */
#ifndef APP_MODE_H
#define APP_MODE_H

/** 值 0、1 同时是 branch_words[] 的下标。复位后从 NORMAL 开始；按键更新
 * 两个出口 N6、A2 的后继节点，DMA 读到新出口时才开始执行所请求的灯效。 */
typedef enum
{
  APP_MODE_NORMAL = 0, /**< 正常呼吸灯环：N1 -> ... -> N6。 */
  APP_MODE_ALARM = 1  /**< 报警闪烁环：A1 -> A2。 */
} app_mode_t;

#endif
