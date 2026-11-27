# STM32C542RC HAL2 实验工程总览

本仓库面向 **NUCLEO-C542RC / STM32C542RCT6**，包含 5 个由 STM32CubeMX2 导出、使用 STM32 HAL2 和 CMake 构建的独立实验。它们不是一个同时运行所有功能的固件：每个目录都能单独配置、编译和烧录，后烧录的实验会覆盖开发板上原来的固件。

如果你第一次接触 HAL2，建议先读 [工程全景与 HAL2 文件结构](Docs/01_工程全景与阅读路线.md)，再按 `01 -> 05` 的顺序看实验。不要从 `stm32c5xx_drivers/` 开始读，那里面是完整的供应商驱动，不是本项目的应用入口。

## 1. 硬件与公共配置

| 项目 | 配置 |
| --- | --- |
| 开发板 | NUCLEO-C542RC |
| MCU | STM32C542RCT6，Arm Cortex-M33 |
| 系统时钟 | 144 MHz |
| 构建系统 | CMake + Ninja |
| 工具链配置 | GNU Tools for STM32 14.3.1 |
| 用户 LED | PA5 |
| 用户按钮 B1 | PC13 |
| ST-LINK 虚拟串口 | USART2，PA2/TX、PA3/RX |
| 串口参数 | 115200 bit/s，8-N-1，无流控 |
| 下载/调试 | 板载 ST-LINK，SWD |

通常只需用一根支持数据传输的 USB 线连接板载 ST-LINK 接口，就能同时获得供电、SWD 和虚拟串口。

## 2. 上板测评速查

| 编号 | 应用代码（从这里读） | 怎么测 | 看什么结果 |
| --- | --- | --- | --- |
| 01 | [LED 与按键](01_LED_Button/01_LED_Button_cmake/main.c) | 松开、按住、再松开 B1 | PA5 的**翻转间隔**依次约为 500、100、500 ms；完整亮灭周期是间隔的两倍。 |
| 02 | [UART DMA 收发](02_UART/02_UART_cmake/app_uart_demo.c) | 从虚拟串口发送 `Hi` 加 CRLF | 事件行报告 4 字节，ASCII 为 `Hi..`，HEX 为 `48 69 0D 0A`；`Echo by DMA:` 后是原始字节。 |
| 03 | [TIM6 中断](03_TIM/03_TIM_cmake/app_timer_toggle.c) | 让固件连续运行，示波器观察 PA5，或在调试器观察 `g_Tim6UpdateCount` | PA5 每 0.5 s 翻转一次；计数每秒增加 2。 |
| 04 | [STOP1 唤醒](04_LowPower/04_LowPower_cmake/app_low_power_demo.c) | 等待进入 STOP1 后，按下并松开 B1 | 串口报告上次模式 `STOP1`、上升沿计数和 `key_flag=1`，PA5 快闪；这不是电流测量。 |
| 05 | [LPDMA 链表](05_DMA_List/05_DMA_List_cmake/Drivers_App/dma_graph.c) | 先观察呼吸灯和串口，再按两次 B1，两次之间等待模式切换 | 链表在节点边界从正常环切到报警环，再切回；日志出现 `[ALARM] Active` 后恢复 `[NORMAL] Cycle Start`，`g_dma_graph.starts` 始终为 1。 |

五项要分别烧录。02、04、05 共用板载 ST-LINK 虚拟串口，终端统一设为 **115200、8-N-1、无流控**。

## 3. 仓库布局

```text
STM32C542RC_Experiments/
├── README.md                         本文：仓库总入口
├── Docs/
│   ├── 01_工程全景与阅读路线.md      HAL2 目录、启动链、代码所有权
│   ├── 02_构建烧录与操作手册.md      编译、下载、串口和验收步骤
│   └── 03_05_DMA_List_详细说明.md    实验 05 的详细设计和阅读路线
├── 01_LED_Button/
│   ├── README.md                     实验 01 说明
│   ├── 01_LED_Button.ioc2            CubeMX2 配置源
│   └── 01_LED_Button_cmake/          可编译 CMake 工程
├── 02_UART/                          结构同上
├── 03_TIM/                           结构同上
├── 04_LowPower/                      结构同上
└── 05_DMA_List/
    ├── README.md                     实验 05 入门说明
    ├── 05_DMA_List.ioc2
    └── 05_DMA_List_cmake/
        └── README.md                 DMA 实验简要说明
```

每个实验的 `.ioc2` 是硬件配置源，`*_cmake/` 是导出的源码工程。修改引脚、时钟、DMA 请求或外设参数时，优先修改 `.ioc2` 并重新生成；本次测评逻辑位于 01 的 `main.c` 应用段、02～04 的 `app_*.c`，以及 05 的 `App/`、`Config/` 和 `Drivers_App/`。

## 4. 最短构建流程

在仓库根目录打开 PowerShell。以实验 01 为例：

```powershell
cd .\01_LED_Button\01_LED_Button_cmake
cube cmake --preset debug_GCC_NUCLEO-C542RC
cube cmake --build --preset debug_GCC_NUCLEO-C542RC
```

输出通常位于：

```text
01_LED_Button/01_LED_Button_cmake/build/debug_GCC_NUCLEO-C542RC/
├── 01_LED_Button.elf
└── 01_LED_Button.map
```

其他实验只需进入对应的 `*_cmake` 目录。05 已固定为最终 DMA 链表路径：

```powershell
cd .\05_DMA_List\05_DMA_List_cmake
cube cmake --preset debug_GCC_NUCLEO-C542RC
cube cmake --build --preset debug_GCC_NUCLEO-C542RC
```

完整的环境检查、直接 CMake 备用方法、烧录命令和串口设置见 [构建烧录与操作手册](Docs/02_构建烧录与操作手册.md)。

## 5. 一次启动经历了什么

五个工程的主路径基本相同：

```text
上电/复位
  -> startup_stm32c542xx.c: Reset_Handler
  -> SystemInit() 和 C 运行库初始化
  -> main()
  -> mx_system_init()
       -> HAL、NVIC、Cache、时钟和已启用外设初始化
  -> App_xxx_Init() / app_run()
  -> while (1) 或 WFI
```

HAL2 生成代码常把外设句柄设为 `static`，应用不直接访问全局 `huart2`、`htim6`，而是调用 `mx_usart2_uart_gethandle()`、`mx_tim6_gethandle()`。这是与很多旧 HAL 教程最容易混淆的地方之一。

## 6. 从哪里开始读代码

推荐顺序：

1. 先读对应实验的 `README.md`，知道预期现象和关键外设。
2. 打开 `.ioc2`，看 Pinout、Clock、外设和 DMA 配置。
3. 看 `*_cmake/main.c`，只追踪初始化和主循环。
4. 看 `app_*.c`；05 则从 `App/app_main.c` 开始。
5. 再看应用直接使用的 `generated/hal/mx_*.c`，理解句柄、参数和 IRQ 入口。
6. 只有需要确认 HAL 内部行为时，才进入 `stm32c5xx_drivers/hal/`。

主要应用入口如下：

```text
01_LED_Button/01_LED_Button_cmake/main.c
02_UART/02_UART_cmake/app_uart_demo.c
03_TIM/03_TIM_cmake/app_timer_toggle.c
04_LowPower/04_LowPower_cmake/app_low_power_demo.c
05_DMA_List/05_DMA_List_cmake/App/app_main.c
05_DMA_List/05_DMA_List_cmake/Drivers_App/dma_graph.c
```

## 7. 修改代码的基本规则

| 内容 | 建议修改位置 |
| --- | --- |
| 引脚、时钟、外设、DMA、NVIC | `.ioc2`，然后用 CubeMX2 重新生成 |
| 主循环和业务状态机 | `main.c`、`app_*.c`、05 的 `App/` |
| 05 的按键改链、LED 和串口数据 | `App/app_main.c` 处理按键；`Drivers_App/dma_graph.c` 定义 UART/PWM 节点 |
| 应用常量 | 05 的 `Config/` 或应用源文件中的宏 |
| 新增应用源文件 | 根 `CMakeLists.txt` 的 `target_sources()` |
| HAL/CMSIS/芯片包 | 原则上不直接修改，先在应用层封装 |

重新生成前先提交或备份自己的修改，并在生成后检查 `CMakeLists.txt`、`main.c` 和应用文件是否仍被纳入构建。更详细的目录解释和再生成检查清单见 [HAL2 文件结构文档](Docs/01_工程全景与阅读路线.md)。

## 8. 文档导航

- [工程全景与 HAL2 文件结构](Docs/01_工程全景与阅读路线.md)：重点解释 HAL2 为什么没有传统 `Core/Src`，每个目录由谁维护，以及中断/构建调用链。
- [构建烧录与操作手册](Docs/02_构建烧录与操作手册.md)：工具检查、配置、编译、烧录、串口与五个实验的验收步骤。
- [实验 05 详细说明](Docs/03_05_DMA_List_详细说明.md)：DMA 链表、PWM 波形、UART 日志、按键改链、诊断和修改规则。
- [实验 01：LED 与按键](01_LED_Button/README.md)
- [实验 02：UART 与 DMA](02_UART/README.md)
- [实验 03：TIM6 定时中断](03_TIM/README.md)
- [实验 04：STOP1 低功耗](04_LowPower/README.md)
- [实验 05：LPDMA linked-list](05_DMA_List/README.md)

## 9. 关于验证

编译成功只能证明语法、符号、静态配置和链接地址在当前工具链下成立，不能替代开发板验证。LED 引脚、按钮有效电平、串口端口以及 DMA 运行时改链的边界，都需要结合原理图、参考手册和上板现象判断。实验 05 的当前设计、阅读路线和验证边界见 [详细说明](Docs/03_05_DMA_List_详细说明.md)。
