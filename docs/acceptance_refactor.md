# B1 重构验收记录

基线为 `app-b1` 的 `8d76af6`，目标板为 STM32H743IIT6 B1。Windows 验收命令为 `.\tools\dev.ps1 check`。第一批统一 Boot 名称、DDR 电压能力和 0006 编码，并将离线验收从单机目录中独立出来。本次在同一基线上继续改造业务、通信、硬件适配及测试入口。[第一批记录](acceptance_batch1.md)

## 本轮全工程重构

固件入口保留原启动顺序。`Core/Src/b1_board_init.c` 集中时钟、安全引脚、外设及上电默认值。Boot 与 App 使用同一个 UID 派生 MAC 函数。PC、RK、B2 和串口网卡各自保留协议入口，编解码与纯业务 C 文件可在没有 HAL、FreeRTOS、lwIP 和 cJSON 头文件的环境中编译。[协议与任务入口](../App/protocol/README.md)

| 后续改动 | 实现位置 | 对应回归入口 |
|---|---|---|
| 测试轮次、重连、停止、结果交付 | `App/protocol/pc/test_round.c`、`test_stop.c`、`pc_test_service.c` | `verify_pc_business.py --all-configs`、`verify_pc_start_c.py` |
| B2 的 0004 应答和重发、RK 的字节流与队列 | `App/tasks/b2`、`App/protocol/b2`、`App/tasks/rk`、`App/protocol/rk` | `verify_b2_station.py`、`verify_rk_transaction.py` |
| EDK 网络交接、串口与 TCP 调试输入 | `App/tasks/net_handoff` 管理会话与网桥，`App/tasks/console` 管理输入和调试连接 | `verify_console_handoff.py`，覆盖共享及独占 IP |
| 0602 的有效位与采样时间、电源和任务活性 | `monitor_snapshot.c` 管理快照时效，`pwr_ctrl.c` 管理电源状态，`task_watchdog.c` 监督任务 | `verify_power_sequence.py`、`verify_watchdog.py` |
| W25 双槽记录、升级镜像、首刷工具 | `BSP/Flash/flash_layout.c`、`BSP/Flash/b1_ota.c`、`boot/`、`tools/firmware_layout.py` | `verify_boot_ip_record.py`、`verify_b1_ota_boot.py`、`verify_b1_ota_image.py`、`test_direct_flash.py` |

### 业务兼容对照

- 直接对原始 `app-b1`（`8d76af6`）执行相同的 B2 SPI 请求，检查应答原始字节、重复包、同 Seq 不同内容、重新上线、改址和灯态调用。保留原改址条件，断线后整轮仍打开、当前操作空闲时可重新分配测试机地址。
- 原始分支与本轮的 PC 编解码分别处理 37 组开始请求、10 个结果包。9,369 字节的对照输出相同。原始电源时序用例分别链接两份生产实现通过。RK 固定报文、CRC、接收分段、超时和看门狗的 tick 回绕用例也在两份实现上通过。
- 对上轮重构 `dca072a` 与本轮，在相同板级替身及九种配置下逐条比对了 758 个 PC 完整报文、2,333 条状态记录和 878 个外部动作。报文的头、Seq 和 JSON 相同，动作顺序相同。
- 直接对原始分支逐字节比较了 4,545 组串口网卡帧，以及 9,216 组 W25 双槽场景的返回码、输出、代次、写入槽和写入内容。Boot 和 App 的旧 MAC 算法也对 8,192 个 UID 作了交叉核对。
- 全量验收从仓库根目录运行 `powershell -ExecutionPolicy Bypass -File tools/dev.ps1 check`。随仓库的 21 套检查覆盖构建、镜像签名、软件接口及设备替身。上述枚举差分是本次额外实测。

### 本轮资源

同一 Windows 路径、GNU Arm 13.3.1、Debug 配置，比较 `dca072a` 和本轮。App Flash 从 360,560 降至 358,496 字节，合并 BIN 从 491,632 降至 489,568 字节，DTCM 从 94,240 降至 93,136 字节。两版的 AXI SRAM 都为 328,928 字节。另用 Cortex-M7 `-Os -fstack-usage` 比较函数自身静态栈，`sn_pack` 从 1,560 降至 56 字节，`sn_feed` 从 1,568 降至 32 字节，`test_poll` 从 536 降至 176 字节。任务栈高水位需在实板运行时测量。

## 前两轮状态和接口归属

| 状态或资源 | 维护位置 | 调用契约 |
|---|---|---|
| 8888 客户端、分帧、发送 Seq 和累计 ACK 水位 | `tcp_task.c` | 接手连接后关闭 listener。完整发送才递增本端 Seq。用 TCP 累计 ACK 判断对端 TCP 栈是否收到完整结果 |
| 整轮、执行类型、执行阶段、业务 cookie | `pc_test_service.c` | PC 适配器传入已解析的请求。受理编码成功后才提交硬件操作，重试结果组包使用已冻结的快照。控制台读取同一个执行阶段 |
| 待交付 FUNC/PARA 结果和重放 | `pc_result_delivery.c` | 独占一份已编码结果。断线保留正文并按新连接 Seq 重建帧头，确认或业务取消后释放 |
| RK 队列、单在途请求、RK Seq | `rk_link.c`、`rk_task.c` | 入队与执行前共用请求校验。RK 工作者分配链路 Seq，超时后等待匹配的迟到事件再接收下一项 |
| 电源事务、配置缓存和就绪令牌 | `pc_power_service.c` | 只通过板级端口操作电源、Boot 和时钟。电源、测试及站点传递业务错误枚举；PC 及控制台输出对应文本 |
| 监测窗口和测量有效性 | `monitor_task.c`、`idd_stats.c` | 服务取得采样快照。ADC 的 SPI、片选、等待、输入对与参考电压由 B1 绑定，器件头可用主机编译器直接编译 |
| Flash 初始化、事务锁和配置保存 | `flash_bsp.c`、`config_save.c` | 启动时成功初始化的 W25 由后续事务复用。启动 IP 与校准共用容量为两项的 FIFO，由一个按需创建的任务写入，完成结果返回提出请求的一方 |

执行阶段、触发事件、连接归属以及 SLT 和 Shmoo 的收尾条件见[测试状态转换表](test_execution_states.md)。PC 命令号、字段、错误名称和结果确认语义沿用[PC 协议](protocol/pc/pc_tcp_protocol_spec.md)。

## 验证范围

Windows 和 Ubuntu 24.04.3 的全新克隆均通过默认 Debug 的 Boot＋App 构建、镜像校验及全部 18 组离线检查，测试后工作树干净。Ubuntu 使用 GNU Arm 13.2.1 和 QEMU 8.2.2；第一方固件编译零警告，固定版本格式检查覆盖改动的 95 个 C/H 文件。Windows 主机 GCC 编译第三方 micro-ecc 测试时报告两条忽略 MSVC pragma 的警告。

| 用例或检查 | 实际执行的路径 |
|---|---|
| 1,000 次连接、半包、粘包、部分发送、ACK 回绕和停滞 | QEMU 运行正式 TCP 任务及分帧器，socket 边界模拟。同步命令处理耗时超过半帧时限后，同一批接收中后续半帧依然可以补齐 |
| 受理、停止、超时和重连 | 正式 PC 分发和执行器覆盖四种站点配置、四种时序/频率组合和独占配置。包含准备中 0104、旧 cookie、训练失败、结果编码失败复用快照、SLT RELEASE 和 Shmoo 遇到发送背压 |
| RK 序号和队列 | QEMU 在正式 RK 任务和编解码器的队列、UART 边界注入事件。核对发送序号、队列满时的重试、错误序号和超时后的恢复顺序 |
| 设备和存储 | 替身验证 SPI 失败后释放片选、W25 忙超时解锁和配置排队。主机运行实际记录、Boot FRU 和 OTA 代码，覆盖旧格式、写入中断、未知格式保护及试运行回退 |
| 编译和结构 | Boot、App 链接及镜像校验。主机 GCC 独立编译业务、AD7124 及 DDR 规则并检查传递依赖。第一方固件源的警告视为错误。固定版本 clang-format 检查修改行 |

协议输入仍校验长度、类型和可编码范围。DDR 多处范围判断由同一能力表及 TPS 精确编码替代，覆盖非法步进且无写入。RK 工作者和入队调用同一校验函数，QEMU 分别在两个入口注入非法请求。器件绑定在初始化时检查，实际 I/O 返回码、事务锁内状态检查和 OFF 收尾仍在各自执行点处理。

## 同路径资源对照

Windows 默认 Debug，GNU Arm 13.3.1。下表的完整重构对应 `21d29f2`，后续 RK 编解码的前后对照见[RK 串口实现基线](protocol/rk/implementation_baseline.md)。三个版本使用相同的源码和构建绝对路径。lwIP 诊断包含源文件路径，单独换目录构建时镜像大小会变化。原基线可链接，但随后 ELF/BIN 下载范围检查失败；其数值取自链接报告和已生成的 BIN。

| 指标 | 原基线 `8d76af6` | 第一批 `ee83bb2` | 完整重构 |
|---|---:|---:|---:|
| App Flash | 359,936 B | 359,584 B | 361,264 B |
| Boot＋App 合并 BIN | 491,008 B | 490,656 B | 492,336 B |
| DTCM | 94,208 B | 94,208 B | 94,240 B |
| AXI SRAM / D2 SRAM | 328,928 / 53,248 B | 328,928 / 53,248 B | 328,928 / 53,248 B |
| TCP / RK / 监测 / 维护配置栈 | 24 / 32 / 4 / 12 KiB | 同左 | 同左 |
| RK 请求 / 响应队列 | 8 / 8 项 | 同左 | 同左 |
| IP 和校准保存任务 | 可各申请 3 KiB 栈 | 同左 | 共用一个 3 KiB 工作者，FIFO 可等待 2 项 |

编译器 `.su` 中，原 TCP 入口自身栈帧为 7,440 B；新版入口为 112 B，客户端循环为 6,288 B，收帧函数为 72 B。这些函数还会调用分发、协议编码和发送函数。RK 任务入口的静态栈帧均为 2,784 B。上述数值用于追踪栈布局，运行时高水位仍须在实板采集。

另用相同的 ARM GCC 13.3.1 `-Os` 和 QEMU `mps2-an500` 测量心跳分发。输入为已分帧的 `0x0002 {}`，计时到正式分发器在内存中写出 20 B 的 `0x0001 {}`。预热 128 次，以 `-icount shift=0,align=off,sleep=off` 重复 9 批，每批 4,096 次并扣除同循环的空函数开销。原基线与新版中位数均为 17,920 个模型 SysTick，即每次 4.375 个模型 tick。网络收发、任务调度、真实 CPU 周期与 Flash 竞争另测。

## 实板验收

本轮采用主机和 Cortex-M7 模型。B1 实机仍需记录上电、停测和故障关断波形，UART TC/DMA 与采样对齐，网络拥塞与重连，Flash 保存与采样并发时的尾延迟，真实断电及 OTA 恢复，以及完整生产周期的堆、任务栈余量和队列峰值。
