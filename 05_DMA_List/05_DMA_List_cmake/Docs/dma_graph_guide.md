# STM32C5 DMA 链表 `dma_graph` 入门说明

本文专门解释本工程中的 `Drivers_App/dma_graph.c` 和
`Drivers_App/dma_graph.h`。目标读者是不熟悉 STM32 DMA、LPDMA 或 DMA
链表的开发者。

相关代码：

- `Drivers_App/dma_graph.h`：对外接口和诊断数据结构。
- `Drivers_App/dma_graph.c`：节点、队列、启动和运行时改链的实现。
- `App/app_main.c`：调用 `dma_graph_build()`、`dma_graph_start()`，并响应按键切换模式。
- `App/app_diagnostics.c`：在 HAL 清理 DMA 通道前保存错误寄存器。
- `generated/hal/stm32c5xx_hal_conf.h` 包含 CubeMX2 生成的 HAL 链表和 DMA 错误码开关。

## 1. 先理解普通 DMA

不使用链表时，CPU 通常需要告诉 DMA 一次搬运的四件事：

1. 从哪里读：源地址。
2. 写到哪里：目的地址。
3. 搬多少：数据长度。
4. 由谁触发：例如 TIM 更新事件或 USART TX 请求。

例如，要把一个字节写到串口，DMA 需要类似下面的配置：

```text
源地址      = 日志字符串当前字符
目的地址    = USART2->TDR
传输方向    = memory -> peripheral
源地址递增  = 递增
目的地址递增 = 固定
数据宽度    = byte
请求源      = USART2_TX
```

如果接下来又想把 PWM 样本写到 TIM2，就需要重新配置：

```text
源地址      = PWM 查找表当前样本
目的地址    = TIM2->CCR1
传输方向    = memory -> peripheral
源地址递增  = 递增
目的地址递增 = 固定
数据宽度    = word
请求源      = TIM2_UPD
```

传统做法是每完成一段数据就由 CPU 重新配置 DMA。这样会带来中断、
时序抖动和 CPU 参与调度的问题。

## 2. DMA 链表解决什么问题

STM32C5 的 LPDMA 链表功能允许把一组 DMA 配置提前写到内存中。每一组
配置叫一个 **node（节点）**。一个节点不是只有地址和长度，它还可以保存
请求源、数据宽度、方向、地址递增等配置。

DMA 执行一个节点时，大致会这样工作：

```text
等待当前节点指定的硬件请求
        |
        v
按照当前节点的 CTR1/CTR2/CBR1/CSAR/CDAR 搬运数据
        |
        v
读取当前节点的 CLLR
        |
        v
根据 CLLR 找到下一个节点
        |
        v
加载下一个节点的配置并继续
```

因此，一个节点可以等待 TIM2 更新事件，下一个节点则可以等待 USART2
发送请求。只要两个节点都挂在同一个 DMA 通道支持的请求路由上，CPU 就
不需要在节点边界介入。

## 3. 本工程的硬件资源关系

本例使用：

| 资源 | 用途 |
| --- | --- |
| `LPDMA1_CH0` | 唯一执行这张 DMA 图的通道 |
| `TIM2_UPD` | PWM 节拍，每 1 ms 产生一次更新请求 |
| `TIM2->CCR1` | PWM 占空比寄存器，DMA 把 32-bit 样本写到这里 |
| `USART2_TX` | UART 发送请求，DMA 把日志字节写到 `USART2->TDR` |
| `USART2->TDR` | UART 发送数据寄存器 |
| SRAM | DMA 节点和 PWM 查找表的存放位置 |

CubeMX2 在 TIM2 的 Update request 下配置了高优先级的 `LPDMA1_CH0` 循环通道。
应用从 TIM2 句柄取出这个通道，用 `normal_q` 启动八节点图。UART 节点选择
`USART2_TX` 请求源，使同一通道也能将日志送到串口。

## 4. 节点结构

HAL 中的 `hal_dma_node_t` 是 DMA 节点寄存器的内存镜像：

| 数组位置 | 寄存器 | 作用 |
| --- | --- | --- |
| `regs[0]` | `CTR1` | 源/目的地址递增、数据宽度、数据处理方式 |
| `regs[1]` | `CTR2` | 请求源、传输方向、触发配置等 |
| `regs[2]` | `CBR1` | 当前节点的传输长度 |
| `regs[3]` | `CSAR` | 源地址 |
| `regs[4]` | `CDAR` | 目的地址 |
| `regs[5]` | `CLLR` | 后继节点地址和寄存器更新位 |
| `info` | HAL 元信息 | 节点格式信息 |

`build_node()` 接收更容易理解的参数：

```text
index       节点在 nodes[] 中的编号
source      源地址
destination 目的地址
size        本节点传输的字节数
timer       true 表示 TIM2 PWM 节点，false 表示 USART2 日志节点
fixed_source 是否每次都从同一个源地址读取
```

### 4.1 UART 节点

例如 `N1`：

```text
源地址       = "[NORMAL] Cycle Start\r\n" 在 Flash 中的地址
目的地址     = USART2->TDR
请求源       = USART2_TX
源地址递增   = 是
目的地址递增 = 否
数据宽度     = byte
```

USART2 每准备好发送下一个字节，就发出 TX DMA 请求，DMA 依次读取日志
字符串并写入同一个 `TDR` 地址。

### 4.2 PWM 节点

例如 `N2`：

```text
源地址       = fade_up 数组的首地址
目的地址     = TIM2->CCR1
请求源       = TIM2_UPD
源地址递增   = 是
目的地址递增 = 否
数据宽度     = word
```

TIM2 每次更新时发出一个 DMA 请求，DMA 取出一个新的 32-bit 占空比样本。
因此 1000 个样本在 1 kHz 更新频率下对应约 1 秒。

### 4.3 暗态保持节点 N6

N6 用于正常模式最后的全暗保持：

```text
源地址       = &dark_zero
目的地址     = TIM2->CCR1
请求源       = TIM2_UPD
源地址递增   = 否
目的地址递增 = 否
样本值       = 0
```

源地址固定意味着 DMA 每次都读取同一个 `dark_zero`，而不是不断读后面的
内存。这样一个 0 值就可以重复写入 `CCR1`，直到 N6 的传输长度耗尽。

## 5. 两条环和一个图

本工程把 8 个节点放在同一个 `nodes[]` 数组中：

```text
正常环：

N1 UART Start
  |
  v
N2 Fade Up
  |
  v
N3 UART Max
  |
  v
N4 Fade Down
  |
  v
N5 UART Done
  |
  v
N6 Dark Hold
  |
  +----------------------> N1


报警环：

A1 UART Alarm
  |
  v
A2 Alarm Flash
  |
  +----------------------> A1
```

`HAL_Q_InsertNode_Tail()` 依次把节点放入 `normal_q` 或 `alarm_q`。
`HAL_Q_SetCircularLinkQ_Head()` 再把队尾的 CLLR 写成队头地址，于是形成
闭环。

这里的 `hal_q_t` 是构建辅助对象，不是额外的硬件 DMA 通道。真正运行时，
DMA 读取的是 `nodes[]` 中的寄存器镜像。

## 6. 为什么节点必须在同一个 64 KB 窗口

STM32C5 的链表跳转地址由两部分组成：

```text
完整节点地址 = CLBAR 高地址部分 + CLLR.LA 低地址偏移
```

`CLBAR` 提供高 16 位，当前节点的 `CLLR.LA` 提供低地址部分。STM32C542RC 的
SRAM1 和 SRAM2 各有 32 KiB，合起来恰好占据 `0x20000000` 至 `0x2000FFFF`
这一个窗口。`dma_graph_build()` 检查 `nodes[]` 首地址按 4 字节对齐，并检查整个
数组都落在 `SRAM1_BASE` 至 `SRAM2_BASE + SRAM2_SIZE`（不含上界）之间。
因此全部节点共享同一个高地址，DMA 可以用各自的低地址找到下一节点。

如果这些条件不满足，CPU 看到的数组地址可能是正确的，但 DMA 根据
`CLBAR + CLLR.LA` 重建出来的地址会错误，常见结果是 ULE 或 DTE。

## 7. CLLR 到底保存什么

对本例的线性寻址节点，`CLLR` 同时包含两类信息：

```text
CLLR
├── LA   后继节点地址偏移
├── UT1  是否更新后继节点 CTR1
├── UT2  是否更新后继节点 CTR2
├── UB1  是否更新后继节点 CBR1
├── USA  是否更新后继节点 CSAR
├── UDA  是否更新后继节点 CDAR
└── ULL  是否更新后继节点 CLLR
```

`LL_DMA_UPDATE_ALL` 是 `UT1 | UT2 | UB1 | USA | UDA | ULL` 的组合。
`HAL_Q_SetCircularLinkQ_Head()` 建好两个环时，N6 和 A2 的 CLLR 已经分别指向
N1、A1，并包含加载后继节点的更新位。应用保存这两个现成的链接字：

```c
branch_words[APP_MODE_NORMAL] =
    nodes[N6].regs[LL_DMA_NODE_CLLR_REG_OFFSET];

branch_words[APP_MODE_ALARM] =
    nodes[A2].regs[LL_DMA_NODE_CLLR_REG_OFFSET];
```

这意味着从 N6 或 A2 跳转时，不仅会找到 N1/A1，还会把目标节点的完整
传输配置加载进 DMA。正是因为 `CTR2` 也被更新，DMA 才能从 PWM 请求
切换到 UART 请求，或从 UART 请求切换回 PWM 请求。

## 8. 启动顺序

`dma_graph_start()` 的顺序不能随意打乱：

```text
开启 USART2
  |
等待 TEACK，确认发送器就绪
  |
开启 USART2 TX DMA request
  |
内存屏障，确保节点内容已经写入
  |
从 normal_q 的 N1 启动 LPDMA1_CH0
  |
开启 DTE/ULE/USE 错误中断
  |
开启 TIM2 Update DMA request
  |
启动 PWM 输出
  |
设置 graph_started=true
```

启动时使用的是 `HAL_DMA_StartLinkedListXfer()`，也就是 silent 模式。
这表示正常的传输完成不需要 CPU 逐节点处理。错误中断仍然通过：

```c
LL_DMA_EnableIT(HAL_DMA_GetLLInstance(graph_dma),
                LL_DMA_IT_DTE | LL_DMA_IT_ULE | LL_DMA_IT_USE);
```

单独打开。这里通过 `graph_dma` 取得与 TIM2 更新请求绑定的实际通道，同时启用数据传输错误、取链错误和配置错误三类中断。

## 9. 运行时改链

按键回调最终调用：

```c
dma_graph_request_mode(APP_MODE_ALARM);
```

函数只改两个内存中的 CLLR word：

```text
normal_link = nodes[N6].regs[5]
alarm_link  = nodes[A2].regs[5]
```

### 9.1 切换到报警环

```text
第一步：A2 -> A1
        先把报警环闭合

第二步：N6 -> A1
        再把正常环出口接到报警环入口
```

切换完成后，DMA 可能还在正常环中完成当前节点，但下一次走到 N6 时会
进入 A1，随后在 A2 和 A1 之间循环。

### 9.2 切换回正常环

```text
第一步：N6 -> N1
        先把正常环闭合

第二步：A2 -> N1
        再把报警环出口接到正常环入口
```

DMA 可能还在报警环中完成当前节点，但下一次走到 A2 时会进入 N1，随后
沿正常环运行。

### 9.3 为什么需要关中断和内存屏障

两个 CLLR 写入不是一个 CPU 原子操作。函数使用：

```c
uint32_t primask = __get_PRIMASK();
__disable_irq();
...
__DMB();
...
__DSB();
__set_PRIMASK(primask);
```

作用分别是：

- 保存原来的中断屏蔽状态；
- 防止按键回调或其它中断在两个 CLLR 写入之间插入；
- `DMB` 保证两个内存写入的观察顺序；
- `DSB` 等待显式内存访问完成后再恢复中断；
- 恢复调用前的 PRIMASK，而不是无条件打开中断。

## 10. 错误诊断

本例关注三类 DMA 错误：

| 错误 | 含义 |
| --- | --- |
| DTE | Data Transfer Error，数据传输错误 |
| ULE | Update Linked-list Error，链表更新错误 |
| USE | User Setting Error，用户配置错误 |

`app_diagnostics.c` 使用链接器 `--wrap=HAL_DMA_IRQHandler`：

```text
LPDMA1_CH0_IRQHandler()
  |
  v
__wrap_HAL_DMA_IRQHandler()
  |
  +--> dma_graph_capture_error()
  |      先读取 CSR/CCR/CBR1/CTR1/CTR2/CLLR/CSAR/CDAR
  |
  +--> __real_HAL_DMA_IRQHandler()
         HAL 清理错误、记录错误码并调用 graph_error()
```

这样做是因为 HAL 的真实错误处理可能会先清除或改变通道状态。如果等
`graph_error()` 里面再读取寄存器，现场可能已经不完整。

`dma_graph_capture_error()` 只保存第一个错误现场，避免后续重复 IRQ 或
错误清理过程覆盖最接近根因的值。

## 11. 初学者建议的阅读顺序

推荐按下面顺序阅读：

1. 看本文第 3、5 节，先建立外设和节点拓扑。
2. 阅读 `dma_graph.h`，理解函数职责和诊断字段。
3. 阅读 `build_node()`，理解一个节点如何描述 UART/PWM 搬运。
4. 阅读 `dma_graph_build()`，观察节点如何被放入两个闭环。
5. 阅读 `dma_graph_start()`，理解外设请求和 DMA 启动时序。
6. 最后阅读 `dma_graph_request_mode()`，理解只改 N6/A2 的原因。
7. 如果需要追 HAL 行为，再查看：
   - `stm32c5xx_drivers/hal/stm32c5xx_hal_dma.h`
   - `stm32c5xx_drivers/hal/stm32c5xx_hal_dma.c`
   - `stm32c5xx_drivers/hal/stm32c5xx_hal_q.c`
   - `stm32c5xx_drivers/ll/stm32c5xx_ll_dma.h`

## 12. 最重要的几个结论

1. DMA 链表节点是“保存在 SRAM 中的 DMA 寄存器配置镜像”。
2. `HAL_Q` 主要负责构建节点之间的 CLLR 链接。
3. `HAL_DMA_StartLinkedListXfer()` 启动后，硬件会自动执行整个队列。
4. 每个节点可以有自己的 request、地址、宽度和长度。
5. 本例用 `LL_DMA_UPDATE_ALL` 保证跨越 N6/A2 分支时加载完整目标节点配置。
6. 所有节点必须位于 DMA 可访问的同一个 64 KB link-address window。
7. 运行时切换不重启 DMA，只修改两个出口节点的 CLLR，并通过写入顺序保证最终进入目标闭环。
