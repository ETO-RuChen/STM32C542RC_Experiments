# file-format: 1.0.0
# 工程 05 的构建入口。CubeMX2 的 cmake/ 目录提供芯片、工具链和生成源码；
# 本文件把灯效、按键和故障诊断接入同一个固件目标 05_DMA_List。
cmake_minimum_required(VERSION 3.30)

# 将各源文件的实际编译命令写入 compile_commands.json，方便跳转到当前使用的头文件。
set(CMAKE_EXPORT_COMPILE_COMMANDS TRUE)
# 交叉编译器使用 Cortex-M33 的目标设置；沿用生成器的设置，跳过 CMake 的编译器可用性试编译。
set(CMAKE_C_COMPILER_FORCED TRUE)
set(CMAKE_CXX_COMPILER_FORCED TRUE)

# 先读开发板的 CPU/FPU 设置和预设指定的工具链，再创建可执行目标。
include(cmake/target.cmake)
include(cmake/${TOOLCHAIN_FILE})

project(05_DMA_List)
add_executable(05_DMA_List)
# files.cmake 加入 main.c 和 main.h；flags.cmake 提供编译、链接选项；
# components.cmake 指定此配置选用的 CMSIS、HAL 和其他组件。
include(cmake/files.cmake)
include(cmake/flags.cmake)
include(cmake/components.cmake)

# 四个手写编译单元分别处理应用流程、故障记录、DMA 节点和 PWM 亮度样本。
target_sources(${CMAKE_PROJECT_NAME} PRIVATE
  App/app_main.c
  App/app_diagnostics.c
  Drivers_App/dma_graph.c
  Drivers_App/pwm_waveform.c
)

# 让应用可以按文件名包含 app_main.h、app_config.h、dma_graph.h 等头文件。
target_include_directories(${CMAKE_PROJECT_NAME} PUBLIC
  App
  Config
  Drivers_App
)

# GNU 链接器把对下列函数的调用转入 app_diagnostics.c 中的 __wrap_ 函数，
# 包装函数再用 __real_ 调用原实现。前四项区分启动失败的具体步骤；最后一项在 HAL
# 清理 DMA 错误标志前保存寄存器现场，供调试器查看。外设配置仍由 CubeMX2 生成。
target_link_options(${CMAKE_PROJECT_NAME} PUBLIC
  "LINKER:--wrap=mx_tim2_init"
  "LINKER:--wrap=mx_usart2_uart_init"
  "LINKER:--wrap=HAL_DMA_Init"
  "LINKER:--wrap=HAL_DMA_SetConfigPeriphLinkedListCircularXfer"
  "LINKER:--wrap=HAL_DMA_IRQHandler"
)
