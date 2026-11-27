#ifndef APP_HAL_OVERRIDES_H
#define APP_HAL_OVERRIDES_H

/* CMake 用 -include 让应用、生成代码和 HAL 在编译时都先看到本文件。
 * 先载入 CubeMX2 默认配置，再覆盖本实验的选项；不直接修改生成的头文件。
 * 某些选项还影响 HAL 句柄内的字段，所有源文件必须看到同一套类型布局。 */
#include "stm32c5xx_hal_conf.h"
/* DMA 出错后的回调使用 HAL_DMA_GetLastErrorCodes，补充 IRQ 入口保存的寄存器现场。 */
#undef USE_HAL_DMA_GET_LAST_ERRORS
#define USE_HAL_DMA_GET_LAST_ERRORS 1U
/* 保留 UART HAL 的最近错误查询能力；正常日志仍由 DMA 直接写 TDR，并不走软件发送。 */
#undef USE_HAL_UART_GET_LAST_ERRORS
#define USE_HAL_UART_GET_LAST_ERRORS 1U
/* 启用 HAL 接口支持的运行时参数检查，让不合法的调用能带着状态返回到故障处理。 */
#undef USE_HAL_CHECK_PARAM
#define USE_HAL_CHECK_PARAM 1U
/* 编入链表相关的类型和 API，供本实验填写节点并从 normal_q 启动 LPDMA。 */
#undef USE_HAL_DMA_LINKEDLIST
#define USE_HAL_DMA_LINKEDLIST 1U

#endif
