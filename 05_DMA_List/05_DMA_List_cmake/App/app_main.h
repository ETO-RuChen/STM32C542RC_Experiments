#ifndef APP_MAIN_H
#define APP_MAIN_H

#include <stdint.h>
#include "stm32_hal.h"
#include "app_mode.h"

typedef enum
{
  APP_FAULT_NONE = 0,
  APP_FAULT_SYSTEM_INIT,
  APP_FAULT_PWM_CONFIGURATION,
  APP_FAULT_PWM_START,
  APP_FAULT_UART_TX,
  APP_FAULT_BUTTON_START,
  APP_FAULT_DMA_CONFIG,
  APP_FAULT_DMA_START,
  APP_FAULT_DMA_RUNTIME,
  APP_FAULT_NODE_MEMORY,
  APP_FAULT_NODE_BUILD,
  APP_FAULT_QUEUE_BUILD,
  APP_FAULT_WAVEFORM,
  APP_FAULT_ILLEGAL_RELINK,
  APP_FAULT_UART_INIT,
  APP_FAULT_TIM_INIT,
  APP_FAULT_DMA_INIT
} app_fault_t;

/** 固定布局的故障快照，便于通过调试器读取。 */
typedef struct
{
  app_fault_t fault;
  uint32_t fault_detail;
  uint32_t system_status;
  uint32_t tim_kernel_hz;
  uint32_t button_events;
  uint32_t ready;
  app_mode_t desired_mode;
  app_fault_t init_fault;
  uint32_t init_detail;
} app_diagnostics_t;

extern volatile app_diagnostics_t g_app_diagnostics;

typedef struct
{
  uint32_t raw_edges;
  uint32_t accepted_events;
  uint32_t rejected_edges;
  uint32_t debounce_restarts;
} bsp_button_diagnostics_t;

extern volatile bsp_button_diagnostics_t g_button_diagnostics;

_Noreturn void app_system_fault(uint32_t system_status);
_Noreturn void app_fault(app_fault_t fault, uint32_t detail);
void app_check_status(hal_status_t status, app_fault_t fault);
_Noreturn void app_run(void);

#endif
