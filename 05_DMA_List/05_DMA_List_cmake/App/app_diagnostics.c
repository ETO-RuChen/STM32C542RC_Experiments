/**
 * @file app_diagnostics.c
 * @brief 用 GNU ld --wrap 截获初始化失败，并在 HAL 清通道前保存 DMA 现场。
 *
 * 这样无需直接修改 CubeMX2 生成的 mx_tim2.c、mx_usart2.c 或 HAL IRQ 源码。
 * 例如链接参数 --wrap=HAL_DMA_Init 把其他目标文件对该函数的引用转到
 * __wrap_HAL_DMA_Init；其中的 __real_HAL_DMA_Init 才调用真正的 HAL 实现。
 * 前四个包装入口原样返回句柄或状态，只在出错时补记信息；第五个针对运行中断。
 * 更换 HAL 版本、链接器或函数名后，必须同步复核 CMake 中的 --wrap 入口。
 */
#include "app_main.h"
#include "dma_graph.h"
#include "mx_tim2.h"
#include "mx_usart2.h"

hal_tim_handle_t *__real_mx_tim2_init(void);
hal_uart_handle_t *__real_mx_usart2_uart_init(void);
hal_status_t __real_HAL_DMA_Init(hal_dma_handle_t *hdma, hal_dma_channel_t instance);
hal_status_t __real_HAL_DMA_SetConfigPeriphDirectXfer(hal_dma_handle_t *hdma,
                                                    const hal_dma_direct_xfer_config_t *config);
void __real_HAL_DMA_IRQHandler(hal_dma_handle_t *hdma);

/**
 * @brief 将最终错误写入 g_app_diagnostics，清除就绪标志并停住应用。
 * @param[in] fault 失败步骤或故障类别，决定调试时应如何解释 detail。
 * @param[in] detail 故障位置的原始信息，例如 HAL 状态、DMA 错误位图或节点编号。
 * @note 不返回；屏蔽可屏蔽中断后，CPU 留在等待循环。
 */
_Noreturn void app_fault(app_fault_t fault, uint32_t detail)
{
  /* 调试器先看 fault，再按类别解释 detail。DSB 等待前面的写操作完成，
   * 然后屏蔽可屏蔽中断，让 CPU 留在此处供检查；这里并未复位 DMA 或外设。 */
  g_app_diagnostics.ready = 0U;
  g_app_diagnostics.fault_detail = detail;
  g_app_diagnostics.fault = fault;
  __DSB();
  __disable_irq();
  for (;;)
  {
    __WFI();
  }
}

/**
 * @brief 保存 mx_system_init() 的失败结果，优先使用初始化包装函数记录的首个内层错误停机。
 * @param[in] system_status 系统初始化实际返回的错误状态；未记录到内层错误时也用它作为诊断值。
 * @note 不返回；两条分支都会进入 app_fault()。
 */
_Noreturn void app_system_fault(uint32_t system_status)
{
  /* 生成的 mx_system_init 可能把多种外设失败都折叠成 SYSTEM_PERIPHERAL_ERROR。
   * 总返回值仍保留；如果包装函数识别到了内层失败，就用更具体的类别停机。 */
  g_app_diagnostics.system_status = system_status;
  if (g_app_diagnostics.init_fault != APP_FAULT_NONE)
  {
    app_fault(g_app_diagnostics.init_fault, g_app_diagnostics.init_detail);
  }
  app_fault(APP_FAULT_SYSTEM_INIT, system_status);
}

/**
 * @brief 将 HAL 报告的失败与正在执行的测评步骤关联；只有 HAL_OK 才返回调用处。
 * @param[in] status 这次 HAL 调用返回的状态码，出错时原样存入 fault_detail。
 * @param[in] fault 调用点指定的失败步骤，例如节点构建或 PWM 启动。
 */
void app_check_status(hal_status_t status, app_fault_t fault)
{
  /* 调用点提供“正在做哪一步”，HAL 提供“这一步为什么没成功”的状态码。 */
  if (status != HAL_OK)
  {
    app_fault(fault, (uint32_t)status);
  }
}

/**
 * @brief 为启动阶段留下第一个可识别的错误，避免外层初始化失败覆盖内层原因。
 * @param[in] fault 此次失败所属的 DMA、TIM2 或 USART2 初始化类别。
 * @param[in] detail HAL 返回的错误状态；只返回空句柄的初始化接口以 HAL_ERROR 记录。
 */
static void init_failed(app_fault_t fault, uint32_t detail)
{
  /* 例如 TIM2 的 DMA 配置先返回错误，外层 TIM2 初始化随后也返回 NULL。
   * 二者是同一次失败链，保留较早的 DMA 记录比只看最后的 NULL 更具体。 */
  if (g_app_diagnostics.init_fault == APP_FAULT_NONE)
  {
    g_app_diagnostics.init_fault = fault;
    g_app_diagnostics.init_detail = detail;
  }
}

/**
 * @brief 调用生成的 TIM2 初始化函数，将其空句柄结果报告为定时器初始化失败。
 * @return 真正初始化函数的结果：成功时为 TIM2 句柄，失败时为 NULL。
 */
hal_tim_handle_t *__wrap_mx_tim2_init(void)
{
  /* ① 生成的 TIM2 初始化用 NULL 表示失败，本入口把它标为定时器初始化错误。 */
  hal_tim_handle_t *handle = __real_mx_tim2_init();
  if (handle == NULL) { init_failed(APP_FAULT_TIM_INIT, HAL_ERROR); }
  return handle;
}

/**
 * @brief 调用生成的 USART2 初始化函数，把串口初始化失败与 TIM2 故障区分开。
 * @return 真正初始化函数的结果：成功时为 USART2 的 UART 句柄，失败时为 NULL。
 */
hal_uart_handle_t *__wrap_mx_usart2_uart_init(void)
{
  /* ② 同样的 NULL 若来自 USART2，则应标为串口初始化错误，而不是 PWM 故障。 */
  hal_uart_handle_t *handle = __real_mx_usart2_uart_init();
  if (handle == NULL) { init_failed(APP_FAULT_UART_INIT, HAL_ERROR); }
  return handle;
}

/**
 * @brief 跟随生成代码初始化 DMA 通道，在外层将错误折叠成 NULL 前记录 HAL 状态。
 * @param[out] hdma 由 HAL 填写实例、回调及初始状态的通道句柄。
 * @param[in] instance 要与该句柄关联的物理 DMA 通道实例。
 * @return 原样返回 HAL_DMA_Init() 的状态，成功为 HAL_OK。
 */
hal_status_t __wrap_HAL_DMA_Init(hal_dma_handle_t *hdma, hal_dma_channel_t instance)
{
  /* ③ 两个外设的生成代码都会初始化各自的 DMA 通道；此时还能取得原始 HAL 状态。 */
  hal_status_t status = __real_HAL_DMA_Init(hdma, instance);
  if (status != HAL_OK) { init_failed(APP_FAULT_DMA_INIT, (uint32_t)status); }
  return status;
}

/**
 * @brief 转发启动阶段的 DMA 外设直接传输配置；若失败，保留原始 HAL 状态。
 * @param[in,out] hdma 已初始化的通道句柄；HAL 据此定位通道，并在成功时更新模式和状态。
 * @param[in] config 生成代码提供的直接传输参数，包括请求源、方向和数据宽度。
 * @return 原样返回 HAL_DMA_SetConfigPeriphDirectXfer() 的状态，成功为 HAL_OK。
 */
hal_status_t __wrap_HAL_DMA_SetConfigPeriphDirectXfer(hal_dma_handle_t *hdma,
                                                    const hal_dma_direct_xfer_config_t *config)
{
  /* ④ 生成代码先配置直接传输；本实验稍后才将 TIM2 的 DMA 改成链表模式。
   * 即使还没开始建链，这一步也可能出错，所以要在这里保留返回值。 */
  hal_status_t status = __real_HAL_DMA_SetConfigPeriphDirectXfer(hdma, config);
  if (status != HAL_OK) { init_failed(APP_FAULT_DMA_INIT, (uint32_t)status); }
  return status;
}

/**
 * @brief 在 HAL 清理通道前尝试保存本实验的首个 DMA 错误现场，随后转交真实中断处理函数。
 * @param[in,out] hdma 触发中断的通道句柄；先用于辨认实验通道，HAL 随后按中断原因更新状态。
 */
void __wrap_HAL_DMA_IRQHandler(hal_dma_handle_t *hdma)
{
  /* ⑤ 此处的顺序与初始化包装相反：先让 dma_graph_capture_error 检查
   * 是否为本图的首个传输/取链/配置错误，保存状态、地址和链接寄存器；
   * 再交给真正的 HAL 清理通道并回调。回来才读可能已不是出错时的值。 */
  dma_graph_capture_error(hdma);
  __real_HAL_DMA_IRQHandler(hdma);
}
