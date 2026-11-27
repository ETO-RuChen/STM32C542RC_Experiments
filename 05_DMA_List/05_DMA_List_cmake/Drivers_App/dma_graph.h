#ifndef DMA_GRAPH_H
#define DMA_GRAPH_H

#include <stdint.h>
#include <stdbool.h>
#include "app_mode.h"
#include "stm32_hal.h"

/* 上板可先看 g_dma_graph 的三个数：node_count 应为 8、starts 应保持 1、error_count 应为 0。
 * 再按 B1，relinks 记录成功提交的改链请求；新环是否已到达，看串口的 [ALARM] / [NORMAL]。 */

/** 单通道 DMA 图的构建、运行、改链和首个错误现场。 */
typedef struct
{
  uint32_t node_count;          /**< 正常环和报警环中的节点总数。 */
  uint32_t first_address;       /**< nodes[] 首地址，用于验证 SRAM/link 窗口。 */
  uint32_t last_address;        /**< nodes[] 最后一个字节地址。 */
  uint32_t starts;              /**< 硬件图启动次数，正常运行时应为 1。 */
  uint32_t error_count;         /**< DMA 错误回调次数。 */
  uint32_t error_codes;         /**< HAL_DMA_GetLastErrorCodes() 结果。 */
  uint32_t error_cllr;          /**< 错误发生前保存的链接寄存器。 */
  uint32_t error_src;           /**< 错误发生前保存的源地址。 */
  uint32_t error_dest;          /**< 错误发生前保存的目的地址。 */
  uint32_t relinks;             /**< 成功提交的运行时改链次数。 */
  uint32_t rejected_relinks;    /**< 图未启动或模式非法而拒绝的次数。 */
  uint32_t error_snapshot_valid;/**< 首个 DMA 寄存器快照有效时为 1。 */
  uint32_t error_csr;           /**< DMA channel status register 快照。 */
  uint32_t error_ccr;           /**< DMA channel control register 快照。 */
  uint32_t error_cbr1;          /**< DMA block remaining register 快照。 */
  uint32_t error_ctr1;          /**< DMA transfer register 1 快照。 */
  uint32_t error_ctr2;          /**< DMA transfer register 2 快照。 */
} dma_graph_diagnostics_t;

extern volatile dma_graph_diagnostics_t g_dma_graph;

/**
 * @brief 生成 PWM 波形表，准备两组 DMA 节点及其后继链接；此时不启动 DMA。
 * @pre 系统外设已经初始化，图尚未启动。
 */
void dma_graph_build(void);
/**
 * @brief 从正常环启动 DMA、串口发送和 TIM2 PWM 输出。
 * @pre 已调用 dma_graph_build()，且 HAL 的毫秒计时仍可用。
 */
void dma_graph_start(void);
/**
 * @brief 请求在正常环与报警环之间切换，不中止正在进行的 DMA 传输。
 * @param[in] mode 目标模式：APP_MODE_NORMAL 或 APP_MODE_ALARM。
 * @retval true 改链请求已提交，不代表 DMA 已经执行到新环。
 * @retval false 图尚未启动或模式非法，未修改任何链路。
 */
bool dma_graph_request_mode(app_mode_t mode);
/**
 * @brief 在 HAL 清理通道前，保存该图首个 DMA 硬件错误的寄存器现场。
 * @param[in] hdma 收到本次中断的 DMA 句柄，供函数检查通道及读取硬件现场。
 */
void dma_graph_capture_error(hal_dma_handle_t *hdma);

#endif
