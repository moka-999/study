# PC–MCU TCP通信协议框架

本文规定PC与MCU之间的报文、命令、JSON字段和应答规则。示例中的编号、测量值和版本仅供格式参考。

## 1. 通信方式

- PC为TCP Client，B1 MCU为TCP Server，服务端口为8888；每块B1一次只服务一个PC连接。
- PC主动连接MCU；连接后由PC发送查询或控制命令，MCU返回响应或测试结果。
- PC 组包时可统一使用 UTF-8 JSON 对象。B1 收齐整帧后按命令号处理。无参请求 `0002/0101/0104/0106/0501/0502/0503/0505/0507/0601` 跳过整个正文，长度为 18 的空正文也可用。有参请求按下文定义读取字段。
- PC–MCU与MCU–RK是两套独立协议，PC侧不处理RK的串口帧或序号。
- 温控由PC直接与B2通信，B1不执行或转发温控命令。

## 2. 报文格式

多字节整数统一使用网络字节序（大端），固定头部18字节。

```text
[Length:4][Version:2][Flag:2][ServiceID:2]
[CommandID:2][Seq:4][Reserved:2][JSON Body:N]
```

| 字段 | 字节数 | 说明 |
|---|---|---|
| Length | 4 | 整包长度，包含18字节头和JSON包体，最大4096字节 |
| Version | 2 | 协议版本，初版为1 |
| Flag | 2 | 包体格式，JSON使用8 |
| ServiceID | 2 | 初版不使用，固定填0；保留字段宽度，不参与命令分发 |
| CommandID | 2 | 命令编号，见下表 |
| Seq | 4 | 发送流水号；PC和MCU分别递增，不回显请求Seq，与RK序号无关 |
| Reserved | 2 | 保留字段，发送时填0 |
| JSON Body | N | 按第 1 节取值。有参命令使用对象，无参命令可省略正文 |

- Length 等于 18 加上正文的实际字节数，接收支持半包、粘包和连续多包。
- 有参请求按字段所在层级取值。扩展值只扫描到边界，不校验内容，例如 `0506` 可发 `{"remark":abcd,"bootMode":"fspiM1"}`。已用字段仍须符合类型、范围和唯一性。未闭合的引号或括号可能使下一字段无法定位，此时返回 `invalidArgument`。
- 每条连接双方发送Seq各自从1开始，完整帧成功提交后加1；u32回绕到0，重连重新从1开始。接收不改变本端计数，允许双向同号。
- Seq只作流水号，不回显、不作业务匹配；关联字段及串行规则见各命令。
- 有参请求的必填字段缺失、格式无效或边界不完整时回 `0006 failed/invalidArgument`。无法恢复的非法头或半帧空闲超过 500 ms 可断连。正常连接空闲不按半帧超时处理。

## 3. 命令编号

0103/0105用于FUNC开始/结果；0106/0107用于整轮开始/结束及镜像结果灯汇总；0108/0109用于PARA开始/结果；010A/010B用于整次SLT开始/结果回送。双方按下表使用命令编号。

| 编号 | 枚举名称 | 用途 |
|---|---|---|
| 0x0000 | None | 未指定命令 |
| 0x0001 | CMD_SERVER_HEART_BEAT | MCU→PC：心跳响应 |
| 0x0002 | CMD_CLIENT_HEART_BEAT | PC→MCU：心跳请求 |
| 0x0003 | CMD_LOGIN_REQ | PC→MCU：登录请求 |
| 0x0004 | CMD_LOGIN_RESP | MCU→PC：登录响应 |
| 0x0005 | CMD_LOGOUT | PC→MCU：登出 |
| 0x0006 | CMD_COMMAND_RESP | MCU→PC：通用命令执行结果（成功、受理或失败） |
| 0x0101 | CMD_QUERY_TESTER_INFO | PC→MCU：查询测试仪信息 |
| 0x0102 | CMD_TESTER_INFO_RESP | MCU→PC：测试仪信息响应 |
| 0x0103 | CMD_START_FUNC_TEST | PC→MCU：开始一个FUNC算法项 |
| 0x0104 | CMD_STOP_TEST | PC→MCU：停止当前执行并关闭RK，保留整轮 |
| 0x0105 | CMD_FUNC_TEST_RESULT_REPORT | MCU→PC：FUNC算法结果 |
| 0x0106 | CMD_START_TEST_ROUND | PC→MCU：整轮开始，无业务参数 |
| 0x0107 | CMD_FINISH_TEST_ROUND | PC→MCU：提交失败芯片清单，结束本轮并更新镜像结果灯 |
| 0x0108 | CMD_START_PARA_TEST | PC→MCU：开始一个PARA算法项 |
| 0x0109 | CMD_PARA_TEST_RESULT_REPORT | MCU→PC：PARA算法结果 |
| 0x010A | CMD_START_SLT_TEST | PC→MCU：开始整次SLT测试 |
| 0x010B | CMD_SLT_TEST_RESULT_SUBMIT | PC→MCU：回送SLT汇总结果 |
| 0x010E | PC_COMMAND_SHMOO_START | PC→MCU，启动独立二维或三维 Shmoo 扫描 |
| 0x010F | PC_COMMAND_SHMOO_RESULT | MCU→PC，逐点上报两颗镜像的结果 |
| 0x0501 | CMD_POWER_ON | PC→MCU：启动RK及内存电源 |
| 0x0502 | CMD_POWER_OFF | PC→MCU：关闭RK及内存电源 |
| 0x0503 | CMD_QUERY_POWER_STATUS | PC→MCU：查询电源状态 |
| 0x0504 | CMD_POWER_STATUS_RESP | MCU→PC：电源状态响应 |
| 0x0505 | CMD_RESET_RK | PC→MCU：RK断电重启 |
| 0x0506 | CMD_SET_BOOT_MODE | PC→MCU：设置RK引导模式 |
| 0x0507 | CMD_QUERY_BOOT_MODE | PC→MCU：查询引导模式 |
| 0x0508 | CMD_BOOT_MODE_RESP | MCU→PC：引导模式响应 |
| 0x0509 | CMD_SET_DDR_CONFIG | PC→MCU：配置LPDDR类型及三轨目标电压 |
| 0x0601 | CMD_QUERY_POWER_MONITOR | PC→MCU：查询电压、电流等采样结果 |
| 0x0602 | CMD_POWER_MONITOR_RESP | MCU→PC：电源采样结果响应 |
| 0x0801 | CMD_QUERY_B2_HEARTBEAT_STATUS | PC→MCU：查询B1–B2保活状态 |
| 0x0802 | CMD_B2_HEARTBEAT_STATUS_RESP | MCU→PC：B1–B2保活状态响应 |
| 0x0901 | CMD_FIRMWARE_UPGRADE_REQUEST | 保留，当前不支持 |
| 0x0902 | CMD_FIRMWARE_UPGRADE_RESP | 保留，当前不发送 |
| 0x0903 | CMD_FIRMWARE_UPGRADE_COMPLETE | 保留，当前不发送 |

温控命令属于PC–B2接口，不在本协议中。无专用响应的控制命令使用0006；业务失败统一使用0006 failed。

### 3.1 请求与响应对应关系

| PC请求 | 成功时MCU响应 | 业务失败时MCU响应 |
|---|---|---|
| 0x0002 心跳 | 0x0001 + `{}` | 无业务参数，收到完整帧即可应答 |
| 0x0101 查询测试仪 | 0x0102 测试仪信息 | 0x0006 failed |
| 0x0103 FUNC开始 | 0x0006 accepted；完整启动准备另回completed；最终结果0x0105 | 0x0006 failed |
| 0x0106 整轮开始 | 0x0006 completed，本轮已开始 | 0x0006 failed |
| 0x0107 整轮结束 | 0x0006 completed，RK/DDR 已下电、本轮已收尾、结果灯已更新 | 0x0006 failed |
| 0x0108 PARA开始 | 0x0006 accepted；完整启动准备另回completed；最终结果0x0109 | 0x0006 failed |
| 0x010A SLT开始 | 0x0006 accepted；电源/Boot准备完成另回completed，MCU不上传SLT最终结果 | 0x0006 failed |
| 0x010B SLT结果回送 | 0x0006 completed，确认接收PC汇总结果 | 0x0006 failed |
| 0x0501 上电 | 0x0006 accepted→completed；已ON直接completed | 0x0006 failed |
| 0x0502 下电 | 0x0006 accepted/completed | 0x0006 failed |
| 0x0503 查询电源 | 0x0504 电源状态 | 0x0006 failed |
| 0x0505 重启RK | 0x0006 accepted→completed（本轮RK启动心跳确认后完成） | 0x0006 failed |
| 0x0506 设置Boot模式 | 0x0006 completed | 0x0006 failed |
| 0x0507 查询Boot模式 | 0x0508 Boot模式信息 | 0x0006 failed |
| 0x0509 设置DDR配置 | 0x0006 completed | 0x0006 failed |
| 0x0601 查询电源采样 | 0x0602 最新采样及统计结果 | 0x0006 failed |
| 0x0901～0x0903保留命令 | 不执行 | 0x0006 failed/notSupported |

## 4. 指令与JSON包体

### 4.1 心跳（0x0001 / 0x0002）

PC 发送 `0x0002`，包体可以是 `{}` 或带扩展字段的对象，例如 `{"serverid":"123456"}`。MCU 回复 `0x0001` 和 `{}`。双方各自使用本端递增的 Seq。

### 4.2 登录请求（0x0003）

### 4.3 登录响应（0x0004）

### 4.4 登出（0x0005）

### 4.5 通用命令执行结果（0x0006）

失败应答格式：

```json
{
  "requestCommandId": 1283,
  "status": "failed",
  "errorCode": "invalidArgument"
}
```

| 字段 | 类型 | 含义 |
|---|---|---|
| requestCommandId | integer | 对应PC请求命令号，十进制 |
| status | string | accepted=已受理；completed=操作完成；failed=失败 |
| errorCode | string | 仅失败应答携带，见下表 |
| algorithmIndex | integer/null | FUNC/PARA带回合法请求index；SLT填null；其他命令省略 |

同步控制成功示例：

```json
{
  "requestCommandId": 1289,
  "status": "completed"
}
```

| errorCode | 含义 |
|---|---|
| invalidArgument / invalidDirection | 参数或发送方向错误 |
| notSupported / invalidState | 命令未支持或当前状态不允许 |
| busy | 已有测试或互斥操作在途 |
| notReady / notConfigured | 设备未就绪或必要配置缺失 |
| executionFailed / txFailed | 执行或发送失败 |
| timeout | 等待超时，不等于芯片FAIL |

accepted及启动completed均不表示算法完成。FUNC/PARA请求index无效时不回填伪造编号。

### 4.6 查询测试仪信息及响应（0x0101 / 0x0102）

请求命令0x0101，包体：

```json
{}
```

响应命令0x0102，包体示例：

```json
{
  "testerName": "JMCT-4000",
  "testerVersion": "D00",
  "testBoard": "RK3588_test"
}
```

| 字段 | 类型 | 含义 |
|---|---|---|
| testerName | string | 测试仪名称 |
| testerVersion | string | 测试仪硬件版本 |
| testBoard | string | 测试板名称 |

仅查询后返回，连接建立时不主动推送；接收端允许后续扩展字段。

### 4.7 FUNC开始测试（0x0103）

PC→MCU，每次提交一个FUNC算法。

```json
{
  "algorithmType": "functional",
  "algorithmName": "mats",
  "algorithmIndex": 1,
  "TimingParameters": {
    "Freq": "",
    "CASReadLatency": "",
    "CASWriteLatency": "",
    "tRC": "",
    "tRCD": "",
    "tRFC": "",
    "tRP": "",
    "tRAS": "",
    "tRRD": "",
    "BurstLength": "",
    "ODT": "",
    "tREFI": ""
  },
  "power": {
    "memoryType": "LPDDR4X",
    "vdd1": "1800",
    "vdd2": "1100",
    "vddq": "600"
  },
  "reboot": true,
  "bootMode": "emmc"
}
```

| 字段 | 类型 | 含义 |
|---|---|---|
| algorithmType | string | 固定functional |
| algorithmName | string | 已支持的FUNC算法名，如mats、gtest-xor；区分大小写 |
| algorithmIndex | integer | PC计划项编号0..4294967295；同一轮不同项不复用，响应及结果原样带回 |
| power | object/null | DDR初始化/训练目标；仅当RK已就绪且B1电源ON时，可与bootMode同填null、reboot=false以保持现状 |
| power.memoryType | string | LPDDR4或LPDDR4X |
| power.vdd1 / vdd2 / vddq | string | power为对象时三项必填；绝对mV，仅含ASCII数字0～9的非空字符串；标称值、步进及范围见4.24 |
| reboot | boolean | true要求冷重启；false允许复用有效启动配置，仍受下方重启规则约束 |
| bootMode | string/null | 启动介质，取值见4.21；null仅配合power:null、reboot:false，空字符串无效 |
| timeoutMs | integer 可选 | 省略或0不限算法等待；非零1..86400000ms；不是启动等待时限 |
| TimingParameters | object 必填 | 默认填{}；子字段可部分提供，均为字符串；当前仅校验保存，不写RK |

七个根字段必填，含TimingParameters；仅timeoutMs可省略。TimingParameters须为对象，使用默认时序填{}，缺失或null回invalidArgument。附加字段会被忽略，power 仅取本次请求的配置。

TimingParameters子字段均为可选字符串，可只填部分项或空字符串。未填项不补默认值、不继承上一请求。当前仅校验保存，不写RK；accepted/completed不表示时序已生效。

| 子字段 | 类型 | 含义 |
|---|---|---|
| Freq | string | 目标频率 |
| CASReadLatency | string | CAS读延迟 |
| CASWriteLatency | string | CAS写延迟 |
| tRC | string | 同一bank相邻Activate的最小间隔 |
| tRCD | string | Activate到Read/Write的最小间隔 |
| tRFC | string | 刷新恢复时间 |
| tRP | string | Precharge到Activate的最小间隔 |
| tRAS | string | Activate到Precharge的最小间隔 |
| tRRD | string | 不同bank的Activate最小间隔 |
| BurstLength | string | 突发长度，取值待RK确认 |
| ODT | string | 终端匹配配置，保留 |
| tREFI | string | 刷新间隔 |

#### 电压与重启规则

- PC须确认DDR电压及三轨组合安全，并确保RK允许断电、不在写盘；MCU只校验器件可编码范围和步进。
- power为对象时，内存类型、电压或Boot改变，或启动配置未知/失效，MCU强制冷重启；reboot=false不能取消。运行期调压另用0509。

#### 应答与推进

| 应答 | 含义与PC处理 |
|---|---|
| 0006 accepted | 已受理，尚未完成测试 |
| 0006 completed | 启动准备及算法提交完成；外部已启动模式不发送此应答 |
| 0105 | 最终结果；PC核对当前algorithmIndex后再推进下一项 |
| 0006 failed | 请求或执行失败，非芯片FAIL；busy表示占用，超时不会自动重试或重启 |

0006的requestCommandId=259，合法algorithmIndex原样带回。测试期间心跳、查询可继续；新测试、改电源/Boot/电压可能返回busy。

单上位机运行 FUNC/PARA 时，8888 断线后保留本轮。PC 重连同一块 B1 的 8888 即可继续接收，原测试无需重发 `0106`、`0103` 或 `0108`。若结果已生成，MCU 在新连接自动发送 PC 的 TCP 栈尚未完整确认的 `0105` 或 `0109`，使用新连接的 Seq。PC 无需发送业务确认包。

结果保存在 MCU RAM。若 PC 已收到完整结果而最后的 TCP 确认丢失，重连后可能收到同一结果，PC 可按当前轮次和算法项去重。MCU 复位后缓存失效。主动停止、结束整轮或关站会废弃待发结果。

### 4.8 停止测试（0x0104）

PC→MCU，无必填字段，示例为 `{}`。停止当前FUNC、PARA或SLT，废弃尚未交付的结果，沿既有电源流程关闭RK；不等待RK取消应答或EDK RELEASE。真实OFF、串口恢复和内部队列清理完成后，回复：

```json
{"requestCommandId":260,"status":"completed"}
```

不额外回复accepted；completed只表示停止及清理完成，不表示测试PASS或SLT报告已上传。停止期间下一测试返回busy，心跳/查询继续；失败回0006 failed并保留占用，可再次0104重试。收到completed后，同一0106内可下发任意下一项，因RK已OFF，应使用完整power/bootMode启动配置。整轮结束和结果灯仍由0107决定。

无需先0106即可停止；已OFF也执行清理。停止将取代未完成的启动/电源操作，不再补其旧completed。断线仍完成停止，但不向新连接补发响应；旧轮随断线结束。SLT强制停止可能中断XML/HTML上传。

### 4.9 FUNC结果上报（0x0105）

MCU→PC。每个FUNC算法上报一包，当前为两个镜像各一颗DDR的结果；siteId和共轨measurementData在顶层。镜像类似DIMM分组，可包含多颗芯片，physicalAddr用于区分镜像内芯片。PC按当前algorithmIndex推进计划，跨计划或重连不能仅凭index认领。

#### 4.9.1 统一结果结构

以下为功能测试示例：镜像0的芯片FAIL，镜像1的芯片PASS；编号、地址、耗时和测量值仅作示意。

```json
{
  "siteId": "1",
  "algorithmType": "functional",
  "algorithmName": "mats",
  "algorithmIndex": 1,
  "testTimeMs": 42000,
  "testResults": [
    {
      "mirrorIndex": 0,
      "testStatus": 0,
      "resultDesc": {"firstErrorAddress": "0x0000000012345678", "errorType": "SAF"},
      "physicalAddr": ""
    },
    {
      "mirrorIndex": 1,
      "testStatus": 1,
      "resultDesc": {"firstErrorAddress": null, "errorType": ""},
      "physicalAddr": ""
    }
  ],
  "measurementData": {
    "Vdd1Ave": 1800, "Vdd1Peak": 1810, "Vdd1Min": 1790,
    "Vdd2Ave": 1100, "Vdd2Peak": 1110, "Vdd2Min": 1090,
    "VddqAve": 600, "VddqPeak": 610, "VddqMin": 590,
    "Idd1Ave": 300, "Idd1Peak": 330, "Idd1Min": 270,
    "Idd2Ave": 140, "Idd2Peak": 155, "Idd2Min": 125,
    "IddqAve": 85, "IddqPeak": 95, "IddqMin": 70
  }
}
```

#### 4.9.2 字段及测量规则

| 位置/字段 | 类型 | 含义 |
|---|---|---|
| `siteId` | string | 本次B1板标识，未配置为空字符串；本板所有结果共用 |
| `algorithmType` | string | 本命令固定functional；其他类使用各自结果命令，见4.13及4.15 |
| `algorithmName` | string | 算法名称，与请求一致 |
| `algorithmIndex` | int | PC测试计划项编号，与请求一致 |
| `testTimeMs` | uint64/null | 整体算法耗时ms；FUNC取RK原值，不含PC等待；未提供时null |
| `testResults` | array | 当前两项，按镜像0、1排序，各含一颗DDR结果 |
| ↳ `mirrorIndex` | int | 镜像索引，当前为0或1；不是镜像内芯片编号 |
| ↳ `testStatus` | int | 本颗结论：0=FAIL，1=PASS |
| ↳ `resultDesc` | object | 本颗结果说明，子字段由algorithmType决定 |
| ↳↳ `firstErrorAddress` | string/null | FUNC失败首错地址：0x加16位十六进制；FAIL地址0保留完整零地址，PASS为null |
| ↳↳ `errorType` | string | FUNC错误类型，如SAF；PASS或RK未提供类型时为空字符串 |
| ↳ `physicalAddr` | string | 镜像内物理芯片标识；当前每镜像一颗时填空，不是首错内存地址 |
| `measurementData` | object/null | 顶层共享统计，不重复放到两颗结果里；字段为数字或null，不含state |

| 测量项 | 单位 / 规则 |
|---|---|
| Vdd1 / Vdd2 / Vddq | 三轨电压，mV |
| Idd1 / Idd2 / Iddq | 三轨电流，mA；两颗合计，不代表单颗 |
| Ave / Peak / Min | 各项后缀：平均、采样最大、采样最小，共18项；不保证捕获瞬态尖峰 |

电流平均值按四舍五入保留最多3位小数（0.001mA）；仍为JSON数字，不补尾随零。无有效样本的字段为null。0109及0602统计采用相同精度。
| 无有效数据 | 对应值为null；完全无数据时measurementData=null，不用0代替 |
| 统计区间 | 本次算法投递前清零、结束冻结；不计启动准备，查询不清零 |

B1 的 FUNC 结果优先采用本次窗口内的 AD7124 电压样本。某一路没有有效 AD 样本时，该路使用同一窗口内 PAC1934 的 VBUS 样本统计。两种来源分别计算。电流仍取 PAC1934，有效样本只有一个时，该项的平均、最大、最小值相同。

B1 上报的 AD 电压按本板 VDD1、VDD2、VDDQ 各自确认的系数换算，再参与平均、最大和最小值统计。上电稳态期间以 PAC VBUS 对照选取 1.000 或 1.010，尚未确认的轨用 1.000。0105、0109 和 0602 使用同一换算；短 FUNC 回退到 PAC 的轨直接使用 PAC 读数。PC 下发的 TPS 目标电压按原值执行。

采样异常不等于芯片FAIL；0107提前结束后的结果不再上报。SLT格式见4.15，PARA格式见4.13。

### 4.10 整轮开始（0x0106）

PC→MCU。`0106` 无参数，收到完整帧即按当前状态尝试开轮。`{}`、`{"abcd":"abcd"}`、`{"abcd":abcd,}` 在该命令上的效果相同。

```json
{}
```

- 应答：0006 completed，requestCommandId=262；已有整轮或测试占用时回busy。
- 是否加热和测试期间灯态由B1通过B2通信获取，实际加热仍由PC控制B2。
- B1 DDR 整轮内，在线 B2 已通知高温的 DDR 镜像闪烁，其他结果灯熄灭。B2 失联时高温灯熄灭。
- 顺序：0106 → 串行FUNC/SLT/PARA → 0107。FUNC等待0105；PARA等待0109；SLT由PC回送010B并等待确认。
- 未先完成0106时，FUNC/PARA/SLT开始返回0006 failed/invalidState。
- FUNC/PARA的algorithmIndex在本轮内区分算法项；SLT的algorithmIndex固定null。
- 本命令不启动算法或切换电源；灯态不是已达温、已冷却或可触碰的判据。

### 4.11 整轮结束（0x0107）

PC→MCU。提交本轮失败芯片清单并结束本轮；只列失败芯片，正常芯片不列入。示例为镜像0和1各有一颗芯片失败。

```json
{
  "failChips": [
    {
      "physicalAddr": "",
      "mirrorIndex": 0
    },
    {
      "physicalAddr": "",
      "mirrorIndex": 1
    }
  ]
}
```

| 字段 | 类型 | 含义 |
|---|---|---|
| failChips | array | 必填，每项对应一颗失败芯片；全部通过时填空数组[] |
| ↳ physicalAddr | string | 镜像内物理芯片标识；当前每镜像一颗时可填空，多颗时填写具体标识 |
| ↳ mirrorIndex | integer | 所属镜像索引，沿用整数；同一镜像多颗失败时可重复该索引，由physicalAddr区分 |

- 应答：0006 completed，requestCommandId=263。
- B1 DDR 整轮使用镜像 0 和 1。清单中出现的 DDR 镜像亮 FAIL，其余参与的 DDR 镜像亮 PASS。`{"failChips":[]}` 时两组 DDR 灯均显示 PASS，已屏蔽的 DUT 灯保持熄灭。
- 镜像 2 对应 eMCP，协议仍接受该编号，DDR 整轮中 eMCP 灯保持熄灭。其他编号整包回 `invalidArgument`。
- PC须提交完整汇总；MCU完整校验清单后统一更新结果灯，报文错误不部分更新。
- 合法的 0107 会关闭 RK/DDR；提前结束时，当前项未交付的结果作废。MCU 确认 OFF 并完成收尾后回 completed，下电失败回 failed。B2 加热由 PC 与 B2 单独控制。
- 若已发送 0104 正在停止本轮，0107 共用同一次下电。MCU 分别以 requestCommandId=260 和 263 应答。
- FUNC/PARA 在冷启动等待心跳超时时也会关闭 RK/DDR。PC 收到本项训练失败的 0105/0109 后，同一轮的下一项可直接携带新的电源和启动配置，或发送 0107 收尾。

### 4.12 PARA开始测试（0x0108）

PC→MCU，每次提交一个PARA算法。请求结构、电压/重启规则及外部已启动模式与4.7一致。

```json
{
  "algorithmType": "parametric",
  "algorithmName": "idd_0",
  "algorithmIndex": 1,
  "TimingParameters": {
    "Freq": "",
    "CASReadLatency": "",
    "CASWriteLatency": "",
    "tRC": "",
    "tRCD": "",
    "tRFC": "",
    "tRP": "",
    "tRAS": "",
    "tRRD": "",
    "BurstLength": "",
    "ODT": "",
    "tREFI": ""
  },
  "power": {
    "memoryType": "LPDDR4X",
    "vdd1": "1800",
    "vdd2": "1100",
    "vddq": "600"
  },
  "reboot": false,
  "bootMode": "fspiM1"
}
```

| 字段 | 类型 | 含义 |
|---|---|---|
| algorithmType | string | 固定parametric |
| algorithmName | string | IDD算法名称，按双方约定填写，区分大小写 |
| algorithmIndex | integer | PC计划项编号，与FUNC相同，响应和结果原样带回 |
| power / reboot / bootMode | object/null / boolean / string/null | 与4.7相同；示例reboot=false仍受配置变化重启规则约束 |
| TimingParameters | object 必填 | 默认填{}，不可缺失或null；子字段同4.7，仅校验保存，不写RK |
| timeoutMs | integer 可选 | 与4.7相同；不是测量窗口 |

- 先完成0106，再发送0108；同一时刻只允许一个FUNC/PARA/SLT测试。
- 应答为0006 accepted；完整启动准备另回completed；requestCommandId=264，algorithmIndex原样带回。
- 最终结果为0109，PC收到对应结果后再推进；准备或通信失败为0006 failed，不作为芯片FAIL。
- 当前仅下发算法编号并等待RK最终结果；进入/退出及专用IDD测量窗口后续接入，PC不增加action字段。

### 4.13 PARA结果上报（0x0109）

MCU→PC。结构复用4.9，algorithmType固定parametric，名称及index与0108请求一致。

```json
{
  "siteId": "1",
  "algorithmType": "parametric",
  "algorithmName": "idd_0",
  "algorithmIndex": 1,
  "testTimeMs": 1000,
  "testResults": [
    {
      "mirrorIndex": 0,
      "testStatus": 1,
      "resultDesc": {"firstErrorAddress": null, "errorType": ""},
      "physicalAddr": ""
    },
    {
      "mirrorIndex": 1,
      "testStatus": 1,
      "resultDesc": {"firstErrorAddress": null, "errorType": ""},
      "physicalAddr": ""
    }
  ],
  "measurementData": null
}
```

| 字段 | 规则 |
|---|---|
| testResults / resultDesc | 沿用RK两颗结果及首错信息；没有错误类型时errorType为空字符串 |
| testStatus | 0=FAIL、1=PASS，来自RK结果；MCU不根据共轨电流自动作IDD限值判定 |
| measurementData | 与4.9相同的18项共享统计；示例null表示无有效测量数据 |
| 统计区间 | 当前为本次算法执行期间统计，不代表已对齐标准IDD稳定测量窗口 |

没有RK最终结果时不伪造0109；采样缺失或通信失败不当作DDR FAIL。

### 4.14 SLT开始测试（0x010A）

PC→MCU。启动整次SLT，MCU准备电源和EDK启动介质；具体算法及报告走PC/RK与服务器通路。

```json
{
  "algorithmType": "slt",
  "algorithmName": "memtest86",
  "algorithmIndex": null,
  "TimingParameters": {},
  "power": {
    "memoryType": "LPDDR4X",
    "vdd1": "1800",
    "vdd2": "1100",
    "vddq": "600"
  },
  "reboot": true,
  "bootMode": "emmc"
}
```

| 字段 | 类型 | 含义 |
|---|---|---|
| algorithmType | string | 固定slt |
| algorithmName | string | 固定memtest86，大小写严格匹配；结果回送时一致 |
| algorithmIndex | null | 保留字段，固定JSON null，不逐算法编号 |
| power | object | 沿用4.7的memoryType及三轨字符串mV，非null |
| reboot | boolean | 沿用4.7重启规则，false不能绕过配置变化所需重启 |
| bootMode | string | 实际EDK启动介质；取值见4.21，非空且非null |
| TimingParameters | object 必填 | 默认填{}；子字段可部分提供，均为字符串；当前仅校验保存，不写RK |

- 七个根字段全部必填；TimingParameters默认填{}，缺失或null回invalidArgument。不带timeoutMs；电压范围、步进和安全责任沿用4.7。
- 应答：0006 accepted → completed，requestCommandId=266、algorithmIndex=null；completed仅表示电源/Boot准备完成，不是SLT测试完成。
- MCU不等待RK心跳、不下发串口算法，也不检查EDK或报告服务是否启动。
- PC确认实际启动、取得SLT报告后发送010B；示例emmc须与实际EDK部署位置一致。

### 4.15 SLT结果回送（0x010B）

PC→MCU。回送整次SLT的汇总结论，当前两个镜像各一颗DDR，不逐算法回送；保留统一结果字段，无内容填空。

```json
{
  "siteId": "1",
  "algorithmType": "slt",
  "algorithmName": "memtest86",
  "algorithmIndex": null,
  "testTimeMs": null,
  "testResults": [
    {"mirrorIndex": 0, "testStatus": 1, "resultDesc": null, "physicalAddr": ""},
    {"mirrorIndex": 1, "testStatus": 1, "resultDesc": null, "physicalAddr": ""}
  ],
  "measurementData": null
}
```

| 字段 | 类型 | 含义 |
|---|---|---|
| siteId | string | B1板标识，未配置为空字符串 |
| algorithmType / algorithmName | string | slt及开始请求中的名称 |
| algorithmIndex | null | 固定JSON null，不用于逐算法配对 |
| testTimeMs | uint64/null | 整次SLT实际耗时ms，未知为null |
| testResults | array | 当前两个镜像各一条DDR汇总结果，按mirrorIndex 0、1排序 |
| ↳ mirrorIndex | integer | 镜像索引，当前为0或1 |
| ↳ testStatus | integer | 对应DDR的SLT汇总结论：0=FAIL，1=PASS |
| ↳ resultDesc | null | 保留，当前填null |
| ↳ physicalAddr | string | 镜像内物理芯片标识；当前每镜像一颗时填空字符串 |
| measurementData | null | 保留，当前填null |

- 应答：0006 completed，requestCommandId=267、algorithmIndex=null；不再回传0105/0109。
- 仅接收当前SLT的结果；格式错误回invalidArgument，无在途SLT、名称不符或已处理回invalidState。
- 保持原TCP连接，siteId与本板配置一致；不支持断线重连后认领旧SLT结果。
- 最终镜像结果灯由0107汇总设置；若已提前结束本轮，010B仅确认SLT结束，不覆盖灯态。

### 4.16 启动RK及内存电源（0x0501）

PC→MCU，请求`{}`。使用已保存的训练目标上电，未设置时用标称值。

- 应答：0006 accepted → completed；已ON直接completed。
- completed不表示RK训练就绪；失败后先查询0503，不自动重发。

### 4.17 关闭RK及内存电源（0x0502）

PC→MCU，请求`{}`，直接关闭RK/DDR电源，不等待RK关机应答。

- 应答：0006 accepted → completed；已OFF直接completed；测试/维护在途回busy。
- PC须先确保RK可断电、不在写盘；此命令不取消算法。失败或超时后查询0503。

### 4.18 查询电源状态（0x0503）

PC→MCU，请求包体如下；成功响应0504。

```json
{}
```

### 4.19 电源状态响应（0x0504）

MCU→PC，响应0503。

```json
{
  "powerState": "off"
}
```

| powerState | 含义 |
|---|---|
| off | 电源已关闭 |
| starting | 上电及配置中 |
| on | 上电及目标配置完成，不表示RK训练成功 |
| stopping | 下电中 |
| fault | 电源故障，已执行故障关断 |

字段类型为string，表示逻辑状态，不是实测电压；实测值查询0601。操作是否完成以0006为准。

### 4.20 RK断电重启（0x0505）

PC→MCU，请求`{}`。在ON状态按原Boot和训练目标断电重启RK，不重启MCU。

- 应答：0006 accepted → completed；completed表示本轮RK初始化就绪。
- PC先确认可断电；OFF回invalidState，测试/维护在途回busy。失败/超时不自动重试，先查询状态。

### 4.21 设置RK引导模式（0x0506）

PC→MCU，仅电源OFF时设置；成功回0006 completed，不自动重启。

```json
{"bootMode":"emmc"}
```

| 字段 | 类型 | 取值 |
|---|---|---|
| bootMode | string | usbMaskrom、sdCard、emmc、fspiM0、fspiM1、fspiM2、emmcSd |

### 4.22 查询RK引导模式（0x0507）

PC→MCU，请求`{}`；成功响应0508。无有效Boot配置时回0006 failed/notConfigured。

### 4.23 引导模式响应（0x0508）

```json
{"bootMode":"emmc","targetMv":600}
```

| 字段 | 类型 | 含义 |
|---|---|---|
| bootMode | string | 最近成功且仍有效的Boot配置，不保证实际启动介质 |
| targetMv | integer | 对应目标DAC电压mV，非实测值 |

### 4.24 配置LPDDR类型及三轨目标电压（0x0509）

PC→MCU，独立调压接口；成功回0006 completed。正常训练目标由0103/010A提交。

```json
{
  "memoryType": "LPDDR4X",
  "vdd1": "1800",
  "vdd2": "1100",
  "vddq": "600"
}
```

这四个字段必填，格式与 4.7 的 power 一致。

| 电源轨 | 可编码电压（mV） | 原生步进（mV） | LPDDR4标称（mV） | LPDDR4X标称（mV） | LPDDR4安全范围（mV） | LPDDR4X安全范围（mV） |
|---|---:|---:|---:|---:|---:|---:|
| VDD1 | 800..3350 | 10 | 1800 | 1800 | 1700..1950 | 1700..1950 |
| VDD2 | 400..1675 | 5 | 1100 | 1100 | 1060..1170 | 1060..1170 |
| VDDQ | 400..1675 | 5 | 1100 | 600 | 1060..1170 | 570..650 |

- OFF：只接受所选类型的三路标称值，用于选择下一次上电类型。
- ON：类型须与当前一致；PC确认DDR已初始化后才可拉偏，在途测试仍受busy限制。
- “可编码电压”是器件可写范围，不是DDR安全范围；PC按安全范围限制选值，并核对被测器件手册及三轨组合要求，不自动遍历极端档位。

### 4.25 查询电源采样结果（0x0601）

PC→MCU，请求`{}`；响应0602。测试期间可轮询，不因算法运行返回busy，也不重置统计。

### 4.26 电源采样结果响应（0x0602）

```json
{
  "sampleAgeMs": 37,
  "samplePowerState": "on",
  "validMask": 3,
  "voltageMv": [1801, 1099, 601],
  "currentMa": [312, 145, 88],
  "powerMw": [562, 159, 53],
  "statistics": {
    "state": "running",
    "voltageAvgMv": [1800, 1100, 600],
    "voltagePeakMv": [1810, 1110, 610],
    "voltageMinMv": [1790, 1090, 590],
    "currentAvgMa": [300, 140, 85],
    "currentPeakMa": [330, 155, 95],
    "currentMinMa": [270, 125, 70]
  }
}
```

| 字段名 | 类型 | 含义 |
|---|---|---|
| sampleAgeMs | integer | 最新快照年龄，单位ms；过期快照不能视为即时测量 |
| samplePowerState | string | 采样时的电源状态 |
| validMask | integer | 仅表示快照有效性：bit0为voltageMv，bit1为currentMa和powerMw；无效组整体省略，不表示统计是否完整 |
| voltageMv | number[3] | 最新电压，单位mV |
| currentMa | number[3] | 最新电流，单位mA |
| powerMw | number[3] | 最新功率，单位mW |
| statistics | object / null | 本次测量阶段累计结果；尚未开始时为null |
| statistics.state | string | 统计状态，见下表 |
| statistics.voltageAvgMv | (number / null)[3] | 平均电压，单位mV |
| statistics.voltagePeakMv | (number / null)[3] | 采样最大电压，单位mV |
| statistics.voltageMinMv | (number / null)[3] | 采样最小电压，单位mV |
| statistics.currentAvgMa | (number / null)[3] | 平均电流，单位mA |
| statistics.currentPeakMa | (number / null)[3] | 采样最大电流，单位mA |
| statistics.currentMinMa | (number / null)[3] | 采样最小电流，单位mA |

| statistics.state | 含义 |
|---|---|
| running | 统计中，数值仍会变化 |
| complete | 统计正常完成，不代表芯片PASS |
| timeout | 窗口结束但有效样本不足，可能保留部分统计 |
| cancelled | 取消、下电或调压等导致中断，可能保留部分统计 |

- 所有数组顺序固定为VDD1、VDD2、VDDQ；使用JSON数字，无有效样本的统计元素为JSON `null`，不能用0代替。
- MCU已完成电流/功率换算，PC直接使用mA/mW，不再乘除电阻系数。
- 不上传统计年龄、样本数量或窗口时长；样本数量与有效性由MCU内部维护。清零、有效测量阶段及冻结规则见4.9.2节。

PC反向发送0x0602时，MCU返回0x0006 failed/invalidDirection。

### 4.27 查询B1–B2保活状态（0x0801）

### 4.28 B1–B2保活状态响应（0x0802）

### 4.29 固件升级请求（0x0901，保留）

当前B1/V2不提供网络升级。合法请求返回0006 failed，errorCode为notSupported；不写Flash、不复位MCU。

### 4.30 固件升级响应（0x0902，保留）

当前不发送。

### 4.31 固件升级完成（0x0903，保留）

当前不发送。0901～0903编号不用于其它业务。

### 4.32 Shmoo 扫描及逐点结果（0x010E / 0x010F）

PC 单独发 `010E`。X 选一路 `vdd1/vdd2/vddq`，按 mV 扫描。Y 选 `Freq`，按闭区间 `[min,max]` 从低到高取 266、533、800、1066、1333、1600、1866、2133 MHz，`y.step` 可省略，填写也不影响选档。上下限都为 -1 时只用默认启动频率。区间内没有可用频点时回 `invalidArgument`。三维时 Z 选一项普通时序。X 和 Z 用正整数步长，X 先递增，其次 Y，最后 Z。

```json
{"algorithmType":"functional","algorithmName":"gtest-rand","memoryType":"LPDDR4X","shmoo":{"x":{"type":"vddq","min":600,"max":605,"step":5},"y":{"type":"Freq","min":400,"max":1200}},"power":{},"reboot":false}
```

示例共六点，每点从 `fspiM1` 冷启动。`power` 和 `reboot` 在此命令中忽略。受理后回 `0006 accepted`，每个坐标发一包 `010F`。两颗镜像分别上报 `shmoopoint` 和 `testStatus`（1 为 PASS，0 为 FAIL）。最后一包的 `shmooprogress` 为 `completed`，其余为 `running`。

## 5. 业务命令补充格式

保留命令后续按“方向与用途、JSON示例、字段表、应答及必要规则”补充；实现流程和调试记录不纳入本协议。
