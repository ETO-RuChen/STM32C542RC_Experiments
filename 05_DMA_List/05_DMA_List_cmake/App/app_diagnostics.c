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

void app_check_status(hal_status_t status, app_fault_t fault)
{
  /* 调用点提供“正在做哪一步”，HAL 提供“这一步为什么没成功”的状态码。 */
  if (status != HAL_OK)
  {
    app_fault(fault, (uint32_t)status);
  }
}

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

hal_tim_handle_t *__wrap_mx_tim2_init(void)
{
  /* ① 生成的 TIM2 初始化用 NULL 表示失败，本入口把它标为定时器初始化错误。 */
  hal_tim_handle_t *handle = __real_mx_tim2_init();
  if (handle == NULL) { init_failed(APP_FAULT_TIM_INIT, HAL_ERROR); }
  return handle;
}

hal_uart_handle_t *__wrap_mx_usart2_uart_init(void)
{
  /* ② 同样的 NULL 若来自 USART2，则应标为串口初始化错误，而不是 PWM 故障。 */
  hal_uart_handle_t *handle = __real_mx_usart2_uart_init();
  if (handle == NULL) { init_failed(APP_FAULT_UART_INIT, HAL_ERROR); }
  return handle;
}

hal_status_t __wrap_HAL_DMA_Init(hal_dma_handle_t *hdma, hal_dma_channel_t instance)
{
  /* ③ 两个外设的生成代码都会初始化各自的 DMA 通道；此时还能取得原始 HAL 状态。 */
  hal_status_t status = __real_HAL_DMA_Init(hdma, instance);
  if (status != HAL_OK) { init_failed(APP_FAULT_DMA_INIT, (uint32_t)status); }
  return status;
}

hal_status_t __wrap_HAL_DMA_SetConfigPeriphDirectXfer(hal_dma_handle_t *hdma,
                                                    const hal_dma_direct_xfer_config_t *config)
{
  /* ④ 生成代码先配置直接传输；本实验稍后才将 TIM2 的 DMA 改成链表模式。
   * 即使还没开始建链，这一步也可能出错，所以要在这里保留返回值。 */
  hal_status_t status = __real_HAL_DMA_SetConfigPeriphDirectXfer(hdma, config);
  if (status != HAL_OK) { init_failed(APP_FAULT_DMA_INIT, (uint32_t)status); }
  return status;
}

void __wrap_HAL_DMA_IRQHandler(hal_dma_handle_t *hdma)
{
  /* ⑤ 此处的顺序与初始化包装相反：先让 dma_graph_capture_error 检查
   * 是否为本图的首个传输/取链/配置错误，保存状态、地址和链接寄存器；
   * 再交给真正的 HAL 清理通道并回调。回来才读可能已不是出错时的值。 */
  dma_graph_capture_error(hdma);
  __real_HAL_DMA_IRQHandler(hdma);
}
