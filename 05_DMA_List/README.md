# 实验 05：LPDMA Linked-List PWM 演示

[返回仓库总览](../README.md)

本实验使用一个 LPDMA 通道自动执行 USART2 日志和 TIM2 PWM 占空比波形。正常模式显示呼吸灯，报警模式显示快速闪烁；PC13/B1 按键通过修改 SRAM 中的 DMA 后继链接切换两种模式。

详细说明和构建命令见 [05_DMA_List_cmake/README.md](05_DMA_List_cmake/README.md)。

按以下顺序读这四个手写源文件即可：

- [app_main.c](05_DMA_List_cmake/App/app_main.c)：启动 DMA、进入 `WFI`；B1 通过 40 ms 消抖后请求切换模式。
- [dma_graph.c](05_DMA_List_cmake/Drivers_App/dma_graph.c)：按执行顺序列出 8 个节点和各自的串口文本，修改 N6/A2 的后继即可切换环。
- [pwm_waveform.c](05_DMA_List_cmake/Drivers_App/pwm_waveform.c)：生成渐亮、渐暗和报警三张占空比表。
- [app_diagnostics.c](05_DMA_List_cmake/App/app_diagnostics.c)：初始化或 DMA 出错时保留首个故障现场。
