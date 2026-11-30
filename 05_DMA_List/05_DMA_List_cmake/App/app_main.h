/**
 * @file app_main.h
 * @brief 应用启动接口、故障码和调试器可读取的运行记录。
 *
 * 调试时先读 g_app_diagnostics 的 ready 与 fault。按键问题继续看
 * g_button_diagnostics；DMA 运行期故障继续看 dma_graph.h 中的 g_dma_graph。
 */
#ifndef APP_MAIN_H
#define APP_MAIN_H

#include <stdint.h>
#include "stm32_hal.h"
#include "app_mode.h"

/** 按实验步骤分类的故障码。fault_detail 记录该次失败的返回值、寄存器值或节点信息。 */
typedef enum
{
  APP_FAULT_NONE = 0,          /**< 尚未记录故障；静态诊断区的复位初值。 */
  APP_FAULT_SYSTEM_INIT,       /**< mx_system_init() 失败，未得到更具体的初始化类别。 */
  APP_FAULT_PWM_CONFIGURATION, /**< TIM2 输入时钟、PSC 或 ARR 与样点设计不符。 */
  APP_FAULT_PWM_START,         /**< 启动 TIM2 通道 1 输出或定时器计数失败。 */
  APP_FAULT_UART_TX,           /**< 启动前等不到发送器就绪，detail 是 USART2->ISR。 */
  APP_FAULT_BUTTON_START,      /**< EXTI13 回调登记或线路中断使能失败。 */
  APP_FAULT_DMA_CONFIG,        /**< 为主 DMA 通道登记运行期错误回调失败。 */
  APP_FAULT_DMA_START,         /**< HAL 未能从正常队列的首节点启动链表。 */
  APP_FAULT_DMA_RUNTIME,       /**< 通道运行中出错；结合 g_dma_graph 的首错快照看。 */
  APP_FAULT_NODE_MEMORY,       /**< 节点数组的对齐、SRAM 范围或链接地址窗口不符合要求。 */
  APP_FAULT_NODE_BUILD,        /**< 节点参数不合法，或 HAL 无法编码这个节点。 */
  APP_FAULT_QUEUE_BUILD,       /**< 初始化队列、接入节点或首尾成环的 HAL 调用失败。 */
  /* 原波形校验码 12 已停用；保留后续编号，便于与历史调试记录对照。 */
  APP_FAULT_ILLEGAL_RELINK = 13, /**< DMA 尚未启动或模式无效，出口修改请求被拒绝。 */
  APP_FAULT_UART_INIT,         /**< CubeMX2 的 USART2 初始化函数返回 NULL。 */
  APP_FAULT_TIM_INIT,          /**< CubeMX2 的 TIM2 初始化函数返回 NULL。 */
  APP_FAULT_DMA_INIT           /**< TIM2 初始化期间，DMA 初始化或循环传输配置失败。 */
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

/**
 * @brief 保存系统初始化的失败状态并停机；若已捕获更具体的外设错误，优先报告该错误。
 * @param[in] system_status mx_system_init() 返回的非 SYSTEM_OK 状态值。
 * @note 不返回；初始化未完成时不能继续启动 DMA 实验。
 */
_Noreturn void app_system_fault(uint32_t system_status);

/**
 * @brief 清除就绪标志，留下最终故障类别及诊断值供调试器读取。
 * @param[in] fault 失败的测评步骤或硬件故障类别。
 * @param[in] detail 与类别配套的诊断值，例如 HAL 状态、节点地址或寄存器读数。
 * @note 不返回；CPU 留在故障等待循环。
 */
_Noreturn void app_fault(app_fault_t fault, uint32_t detail);

/**
 * @brief 检查一次 HAL 操作；HAL_OK 时继续运行，否则记录失败步骤并停机。
 * @param[in] status 刚执行的 HAL 函数返回值。
 * @param[in] fault status 不为 HAL_OK 时记录的应用故障类别。
 */
void app_check_status(hal_status_t status, app_fault_t fault);

/**
 * @brief 在系统初始化成功后启动 DMA 灯效、串口日志和 B1 按键切换。
 * @note 不返回；正常运行时 CPU 等待中断，启动失败则进入故障等待。
 */
_Noreturn void app_run(void);

#endif
