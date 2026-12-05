# B1 协议入口

| 链路 | 字节流或报文 | 状态与业务入口 |
|---|---|---|
| PC ↔ MCU，TCP 8888 | `pc/pc_state_machine.c` 按 18 字节大端头组帧。正文为 UTF-8 JSON。PC 与 MCU 分别维护自己的 32 位发送 Seq。 | `pc/pc_dispatch.c` 分发命令。`pc/test_round.c` 管理轮次、连接与灯态，`pc/test_stop.c` 管理停机收尾和应答归属。 |
| MCU ↔ RK，UART4 | `rk/frame.c` 编解码 TLV，`rk/state_machine.c` 逐字节组帧。最终结果含 3、5 或 7 项 TLV，同一帧可带零至两组颗粒明细。 | `App/tasks/rk/rk_rx_clock.c` 提供任务时基。`rk_link.c` 持有请求与结果队列，`rk_task.c` 核对在途命令、Seq 窗口并交付整份结果。 |
| B2 ↔ MCU，SPI2 | `b2/b2_protocol.c` 在一次片选结束后校验并解码完整报文。分块输入方可使用 `b2_state_machine.c` 的流式接口。B2 的命令与 Seq 独立于 RK。 | `App/tasks/b2/b2_task.c` 管理会话与重发缓存。TCP 任务调用 `b2_service_poll()` 更新站点、地址和镜像热模式。 |
| EDK ↔ MCU，串口网卡 | `serial_net/serial_net.c` 处理 COBS 帧和 CRC32。`ip_guard.c`、`net_mux.c` 处理网络帧。 | `App/tasks/net_handoff/handoff_mcu.c` 管理交接会话与速率，`handoff_bridge.c` 处理 netif、队列与以太网数据。 |

RK 与 B2 共同使用 `common/crc.c` 的 Modbus CRC16。新增字段、命令和重试规则分别由对应链路维护。固件构建将编解码、器件驱动和 PC 业务服务编译为独立目标，均可脱离 STM32 HAL 与 FreeRTOS 头文件检查。
