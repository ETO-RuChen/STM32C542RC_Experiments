#ifndef DMA_GRAPH_H
#define DMA_GRAPH_H

/*
 * 这个头文件是本例 DMA 链表“应用层封装”的公开接口。
 *
 * 对初学者来说，可以先把本文件中的几个名词这样理解：
 *
 *   - node（节点）：
 *       一条“搬运任务”的完整描述，例如“把一段日志写入 USART2->TDR”，
 *       或“把一段 PWM 占空比样本写入 TIM2->CCR1”。
 *
 *   - linked list（链表）：
 *       多个节点按照 CLLR（Linked-list register）中的后继地址串起来。
 *       DMA 完成当前节点后，会自动加载下一个节点的配置，CPU 不需要逐节点
 *       调用 HAL_DMA_Start...()。
 *
 *   - graph（图）：
 *       本例不只有一条单向链，而是有“正常环”和“报警环”两条闭环，
 *       并且可以通过修改两个出口节点的 CLLR，在运行中切换这两条环。
 *
 * 具体的节点布局、CLLR 地址编码和运行时改链过程见：
 *   Docs/dma_graph_guide.md
 */

#include <stdint.h>
#include <stdbool.h>
#include "app_mode.h"
#include "stm32_hal.h"

/* 上板可先看 g_dma_graph 的三个数：node_count 应为 8、starts 应保持 1、error_count 应为 0。
 * 再按 B1，relinks 记录成功提交的改链请求；新环是否已到达，看串口的 [ALARM] / [NORMAL]。 */

/**
 * @brief 单通道 DMA 图的运行统计、地址信息和首个错误现场。
 *
 * 这些字段主要用于调试和故障诊断，不参与 DMA 的正常数据搬运。
 * 结构体本身声明为 volatile 全局变量，是因为其中一部分字段可能在
 * 中断上下文中更新，主循环或调试器也可能在 DMA 运行期间读取它们。
 */
typedef struct
{
  uint32_t node_count;           /**< 两条环合计的节点数量：正常环 6 个，报警环 2 个。 */
  uint32_t first_address;        /**< nodes[] 首地址；用于检查节点是否位于可访问 SRAM。 */
  uint32_t last_address;         /**< nodes[] 最后一个字节地址；与首地址一起检查 64 KB link 窗口。 */
  uint32_t starts;               /**< 调用 HAL_DMA_StartLinkedListXfer() 的次数；正常运行应为 1。 */
  uint32_t error_count;          /**< DMA 错误回调进入次数。 */
  uint32_t error_codes;          /**< HAL_DMA_GetLastErrorCodes() 返回的 HAL 错误位图。 */
  uint32_t error_cllr;           /**< 错误处理前读取到的 DMA CLLR：包含后继节点地址和更新位。 */
  uint32_t error_src;            /**< 错误处理前读取到的 DMA CSAR：当前源地址。 */
  uint32_t error_dest;           /**< 错误处理前读取到的 DMA CDAR：当前目的地址。 */
  uint32_t relinks;              /**< 成功提交的运行时改链次数。 */
  uint32_t rejected_relinks;     /**< 因图尚未启动或模式非法而拒绝的改链请求次数。 */
  uint32_t error_snapshot_valid; /**< 首个 DMA 错误寄存器快照是否已经保存：1 表示有效。 */
  uint32_t error_csr;            /**< DMA CSR（Channel Status Register）错误快照。 */
  uint32_t error_ccr;            /**< DMA CCR（Channel Control Register）错误快照。 */
  uint32_t error_cbr1;           /**< DMA CBR1（Block number/data remaining）错误快照。 */
  uint32_t error_ctr1;           /**< DMA CTR1（地址递增、数据宽度等）错误快照。 */
  uint32_t error_ctr2;           /**< DMA CTR2（请求源、方向、触发等）错误快照。 */
} dma_graph_diagnostics_t;

extern volatile dma_graph_diagnostics_t g_dma_graph;

/**
 * @brief 准备所有 DMA 节点、正常队列和报警队列。
 *
 * 该函数完成的是“软件构图”，不会启动 DMA：
 *   1. 生成 PWM 查找表；
 *   2. 为 N1～N6、A1～A2 填写 DMA 节点寄存器镜像；
 *   3. 使用 HAL_Q 把节点连接成两个闭环；
 *   4. 预先生成 NORMAL/ALARM 两个出口所需的 CLLR word。
 *
 * 必须在 dma_graph_start() 之前调用，且应当只调用一次。
 */
void dma_graph_build(void);

/**
 * @brief 启动唯一的 LPDMA1_CH0 通道以及它服务的外设请求。
 *
 * 启动后，LPDMA1_CH0 会按照 normal_q 的头节点开始执行；
 * TIM2 更新事件负责产生 PWM 节拍，节点中的 request 字段则决定当前
 * 节点等待 TIM2_UPD 还是 USART2_TX 请求。
 */
void dma_graph_start(void);

/**
 * @brief 在 DMA 不停止的情况下切换到指定运行模式。
 *
 * 运行时真正修改的是两个“出口节点”的 CLLR：
 *   - N6：正常环的出口；
 *   - A2：报警环的出口。
 *
 * 函数通过短临界区和内存屏障，先闭合目标环，再把当前环的出口
 * 指向目标环，避免 DMA 在切换瞬间跳入一个未闭合的半成品路径。
 *
 * @param[in] mode 目标模式，只能是 APP_MODE_NORMAL 或 APP_MODE_ALARM。
 * @retval true 改链请求已提交，不代表 DMA 已经执行到新环。
 * @retval false 图尚未启动或 mode 非法，未修改任何链路。
 */
bool dma_graph_request_mode(app_mode_t mode);

/**
 * @brief 在 HAL 清理 DMA 通道之前保存第一个链表相关错误的寄存器现场。
 *
 * HAL 的错误 IRQ 流程可能会在用户错误回调之前复位或清理部分通道状态，
 * 因此 app_diagnostics.c 中的 --wrap 入口会先调用本函数，再进入真实的
 * HAL_DMA_IRQHandler()。
 *
 * @param[in] hdma 收到本次中断的 DMA 句柄，供函数检查通道及读取硬件现场。
 */
void dma_graph_capture_error(hal_dma_handle_t *hdma);

#endif
