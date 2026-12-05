# B1 测试执行状态与交付

同一个 TCP 业务任务串行调用执行器。每项被受理的 FUNC、PARA、SLT、调试 FUNC 和每一个 Shmoo 点都从清空的执行上下文开始，分配新的非零 cookie。整轮、已受理的时序原文、最近成功启动频率和已编码待确认结果有各自的生命周期。

| 当前阶段 | 事件与条件 | 动作 | 下一阶段 |
| --- | --- | --- | --- |
| IDLE | 新请求通过整轮、连接归属、硬件状态和参数检查 | 先编码受理回复并保留候选时序原文。随后按请求启动电源准备、发时序或直接入队。任一步拒绝即丢弃候选 | PREPARING、CONFIGURING 或 RUNNING |
| PREPARING | 电源服务报告本轮准备完成 | 开始推进本轮时序、SPL 就绪及回读门禁 | CONFIGURING |
| PREPARING | FUNC/PARA 的 RK-ready 等待超时 | 生成两颗训练失败结果，保留请求索引和受理时间 | REPORTING |
| CONFIGURING | 当前时序的 RK SENT 到达，且还有待发时序 | 推进一项并等待下一次 SENT | CONFIGURING |
| CONFIGURING | 就绪门禁、回读及首项容量报告门禁完成 | FUNC/PARA 投递算法，SLT 通知 EDK 可接管，冷启动按原合同回复 completed | RUNNING |
| RUNNING | 当前 FUNC/PARA 的 RK 结果或通信失败到达 | 校验 cookie，冻结耗时、测量和结果；PARA 使用 RK 任务交付的 UART TC 和 5 秒采样窗口结果 | REPORTING |
| REPORTING | 普通结果组包失败或离线 | 保存快照等待重试，投递数与采样窗口保持不变 | REPORTING |
| REPORTING | 普通结果成功编码 | 0105/0109 交给独立交付模块，按 TCP 是否确认决定重连重放 | IDLE |
| REPORTING | 已交付 RK 超时错误 | 保留执行占用，拒绝新算法 | WAIT_RECOVERY |
| WAIT_RECOVERY | 收到同一 cookie 的 RECOVERED | 释放占用；忽略其余迟到事件 | IDLE |
| RUNNING（SLT） | RELEASE 发完或在接管前撤销 | 启动下电，经过 WAIT_OFF、WAIT_CLEANUP，等待真实 OFF 和 UART/交接复位。原连接断开后仍清理 | RUNNING，清理完成后 IDLE |
| RUNNING（Shmoo） | 当前点完成或训练失败 | 冻结坐标和失败位；末点先等真实下电。组包失败保持当前点 | REPORTING |
| REPORTING（Shmoo） | 010F 全帧入发送缓冲 | 末点释放；其余点前进一个坐标，按下一个 cookie 冷启动 | IDLE 或 PREPARING |
| 任意 | 0104、需下电的 0107、关站或人工停止获准 | 丢弃待交付结果，撤销在途准备，沿原保护顺序下电并启动 RK 清理 | STOPPING |
| STOPPING | 已确认 OFF、交接空闲、队列和 UART 已清理 | 对原请求完成应答，解除占用。失败记录原因，继续占用并接受重试 | IDLE 或 STOPPING |

PC 适配器负责 JSON 字段、命令应答编码与借用数据的所有权。原文诊断只保留已知时序字符串，包括空串，未知扩展按协议忽略。受理失败保留上一次诊断对象。test_poll(NULL) 允许离线推进。传入输出接口时，执行器依据同步接收结果决定能否推进。test status 从相同的执行阶段读取，另显示电源、Shmoo 和 SLT 的具体等待原因。

离线验证入口为 python tests/verify_pc_business.py --all-configs。用例驱动真实分发、测试服务、RK 队列接口和电源编排，在器件、时钟、队列边界注入事件，覆盖准备时停止、时序与频率开关、结果组包内存不足、断线补发、超时与迟到事件、SLT RELEASE 及 Shmoo 错误。电源波形、UART TC 物理时序和 EDK 实机收尾需实板记录。
