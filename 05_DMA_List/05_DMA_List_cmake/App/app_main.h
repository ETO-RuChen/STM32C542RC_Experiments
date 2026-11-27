#ifndef APP_MAIN_H
#define APP_MAIN_H

#include <stdint.h>
#include "stm32_hal.h"
#include "app_mode.h"

/** 按失败步骤分类，而不是 HAL 自身的错误码。具体返回值或寄存器值另存在 fault_detail。 */
typedef enum
{
  APP_FAULT_NONE = 0,
  APP_FAULT_SYSTEM_INIT,
  APP_FAULT_PWM_CONFIGURATION,
  APP_FAULT_PWM_START,
  APP_FAULT_UART_TX,           /**< 启动前等不到发送器就绪，detail 是 USART2->ISR。 */
  APP_FAULT_BUTTON_START,
  APP_FAULT_DMA_CONFIG,
  APP_FAULT_DMA_START,
  APP_FAULT_DMA_RUNTIME,       /**< 通道运行中出错；结合 g_dma_graph 的首错快照看。 */
  APP_FAULT_NODE_MEMORY,       /**< 节点数组的对齐、SRAM 范围或链接地址窗口不符合要求。 */
  APP_FAULT_NODE_BUILD,        /**< 节点参数不合法，或 HAL 无法编码这个节点。 */
  APP_FAULT_QUEUE_BUILD,       /**< 起队列、依次接入节点或首尾成环的 HAL 调用失败。 */
  APP_FAULT_WAVEFORM,
  APP_FAULT_ILLEGAL_RELINK,
  APP_FAULT_UART_INIT,
  APP_FAULT_TIM_INIT,
  APP_FAULT_DMA_INIT
} app_fault_t;

/** 可直接放进调试器 Watch 的应用记录。它与 DMA 通道寄存器快照分开，
 * 既能在正常测评时看时钟、模式和计数，也能在停机时回看初始化失败。 */
typedef struct
{
  app_fault_t fault;          /**< 停机的最终类别；正常为 APP_FAULT_NONE。 */
  uint32_t fault_detail;      /**< 按 fault 解释：例如 HAL 状态、实际时钟、节点地址或序号。 */
  uint32_t system_status;     /**< 系统初始化失败时，保留 mx_system_init 的原始返回值。 */
  uint32_t tim_kernel_hz;     /**< 启动时从时钟树读得的 TIM2 输入频率，不是 PWM 频率。 */
  uint32_t button_events;     /**< 通过消抖且已成功提交模式切换的次数。 */
  uint32_t ready;             /**< 图已启动且按键已使能时为 1；故障停机时清零。 */
  app_mode_t desired_mode;    /**< 上次成功请求的目标模式，不是 DMA 此刻执行的节点。 */
  app_fault_t init_fault;     /**< 由初始化包装函数记录的第一个错误类别。 */
  uint32_t init_detail;       /**< 与 init_fault 配对的 HAL 错误状态。 */
} app_diagnostics_t;

extern volatile app_diagnostics_t g_app_diagnostics;

/** 单独核对消抖：回调正常结束时，raw_edges = accepted_events + rejected_edges，
 * debounce_restarts = raw_edges，因为被拒绝的边沿也会延长窗口。 */
typedef struct
{
  uint32_t raw_edges;         /**< 有效方向的 EXTI 原始边沿数，含机械抖动。 */
  uint32_t accepted_events;   /**< 到来时 TIM6 已停，允许尝试切换模式的次数。 */
  uint32_t rejected_edges;    /**< 到来时 TIM6 仍在计时，未提交切换的次数。 */
  uint32_t debounce_restarts; /**< 重新启动 TIM6 单脉冲窗口的次数。 */
} bsp_button_diagnostics_t;

extern volatile bsp_button_diagnostics_t g_button_diagnostics;

/* _Noreturn 表示函数不会回到调用点：初始化失败进入故障等待，
 * 正常启动则一直运行实验。app_check_status 仅在 HAL_OK 时返回。 */
_Noreturn void app_system_fault(uint32_t system_status);
_Noreturn void app_fault(app_fault_t fault, uint32_t detail);
void app_check_status(hal_status_t status, app_fault_t fault);
_Noreturn void app_run(void);

#endif
