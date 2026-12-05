/* Typed boundary for the single TCP-task test executor. All pointers are borrowed
 * for the duration of a call. Consumers accept events synchronously so a failed
 * encode can be retried before another result or scan point advances. */
#ifndef TEST_EXECUTION_H
#define TEST_EXECUTION_H

#include "business_error.h"
#include "test_shmoo_plan.h"
#include "rk_ddr_capacity.h"
#include <stddef.h>

typedef enum {
    TEST_IDLE,
    TEST_PREPARING,
    TEST_CONFIGURING,
    TEST_RUNNING,
    TEST_REPORTING,
    TEST_WAIT_RECOVERY,
    TEST_STOPPING
} test_phase_t;
typedef enum { TEST_NONE, TEST_FUNC, TEST_PARA, TEST_SLT, TEST_SHMOO, TEST_CONSOLE } test_kind_t;

typedef struct {
    test_kind_t kind;
    const char *name;
    uint32_t index, timeout_ms;
    bool external_ready, reboot;
    pc_power_target_t power;
    pc_timing_parameters_t timing;
} test_start_request_t;

typedef struct {
    const char *category, *name, *site_id;
    uint32_t index;
    uint64_t elapsed_ms;
    const pc_functional_die_result_t *dies;
    const idd_stats_t *measurement;
    bool training_failed;
} test_algorithm_result_t;

typedef enum { TEST_ACCEPTED, TEST_COMPLETED, TEST_FAILED } test_status_t;
typedef enum { TEST_OUTPUT_ERROR = -1, TEST_NO_OUTPUT = 0, TEST_OUTPUT_READY = 1 } test_output_t;
typedef struct {
    void *context;
    test_output_t (*command)(void *, uint16_t command, test_status_t status, business_error_t error,
                             const uint32_t *index);
    test_output_t (*chips)(void *, const rk_ddr_chip_t chips[RK_DDR_MIRROR_COUNT]);
    test_output_t (*point)(void *, const pc_shmoo_plan_t *, uint8_t failed_mask);
    test_output_t (*algorithm)(void *, uint16_t command, const test_algorithm_result_t *);
} test_sink_t;

static inline test_output_t test_sink_command(uint16_t command, test_status_t status, business_error_t error,
                                              const uint32_t *index, const test_sink_t *sink)
{
    return sink ? sink->command(sink->context, command, status, error, index) : TEST_OUTPUT_ERROR;
}

/* 仅TCP任务调用，须先受理0106。外部已启动模式不设置电压/Boot；B1还要求真实电源ON。
 * 完整配置由正式电源编排准备，READY后才启动统计并投递算法；accepted表示
 * 请求受理，不保证算法已下发。缺少板级配置/RK适配器仍拒绝，不伪造确认。
 * start中的指针只借用至返回；在途上下文保存静态算法目录及必要字段副本。
 * request_command仅允许0103/FUNC或0108/PARA，名称须属于对应RK算法类别。
 * PARA发送101A进入，实际发完后等5ms并采集5s，再发送退出；不等待RK应答。
 * 0109正常完成采集时两颗默认PASS/resultDesc=null。冷启动心跳超时则两颗均报DdrTrainingFailed。
 * board_rk_config.h分别控制普通时序和Freq；关闭后仍校验PC请求，原文副本不改。
 * Freq启用时按本轮目标回复0x35、变化走冷启动且外部模式拒绝非负值；关闭统一使用-1。
 * 普通时序启用时在准备完成后逐项发送，不等待RK回应；发送失败停止，不自动重发。
 * accepted/completed不表示参数已生效；FUNC统计在算法入队前开始；IDD统计以进入帧实际发完为基准。
 */
test_output_t test_start(uint16_t command, const test_start_request_t *, const test_sink_t *);

/** 010A的start须经专用解析器验证，沿用FUNC/PARA的整轮及电源/Boot/时序准备。
 * 沿用同一组普通时序/Freq开关。Freq仅问才回，关闭回复-1；普通时序启用才等心跳并逐项发送。
 * completed只表示本地准备/发送完成，随后自动003E/EDK/PXE；不表示测试通过。
 * RELEASE最终应答发完后自动OFF并恢复串口，才解除执行占用；不等待PC结果解析。
 * 正式流程独立于串口net/start调试入口，仅支持保持PC连接的共存配置。
 */
test_output_t test_slt_start(const test_start_request_t *, const test_sink_t *);

/* 010E校验整张扫描计划，受理后逐点冷启动。每个010F完整入TCP发送缓冲后才推进坐标。 */
test_output_t test_shmoo_start(const pc_shmoo_plan_t *, business_error_t parse_error, const test_sink_t *);

/** 0106建立上位机的整轮；普通FUNC/PARA在8888重连后接续。已有整轮/测试/维护操作时拒绝。
 * 清除上轮结果。仅在线B2明确为高温的DDR镜像闪烁，eMCP灯灭。
 */
test_output_t test_round_begin(const test_sink_t *);

/** 0107在完整JSON校验之后调用；DDR整轮以位0/1显示两组LPDDR结果，eMCP保持灭。
 * 更新结果灯并关闭本轮；停止未完成的测试，确认RK/DDR为OFF及串口清理后回复completed。
 * OFF且无业务时可同步完成；返回NO_RESPONSE时由原连接异步领取最终应答。
 */
test_output_t test_round_end(uint32_t failed_mask, const test_sink_t *);

/* 非阻塞交付异步事件；1=已交付，0=无事件或RK结果等待重试。
 * RK结果只保留一份，组包失败不重发算法、不解除busy、不主动断线；准备阶段
 * 的其他致命错误仍可返回-1。返回1代表接收方已接纳事件，网络发送另行确认。
 * sink=NULL用于后台推进；断线后的普通FUNC/PARA仍冻结测量、耗时，供重连组包。
 */
int test_poll(const test_sink_t *);
test_phase_t test_execution_phase(void);
test_kind_t test_execution_kind(void);
uint32_t test_execution_cookie(void);

/* 1=准备电源、执行中、结果待组包或超时后状态未知；0=无本服务在途请求。 */
int pc_test_service_busy(void);

/* 仅 TCP 上下文调用，含整个测试轮、Shmoo 点间空档和停机收尾。 */
int pc_test_maintenance_busy(void);

/* 唯一TCP任务调用。写入以CRLF结尾的只读测试快照，建议提供256字节。 */
void pc_test_format_status(char *out, size_t capacity);

/* TCP任务确认完整010D已入本连接发送缓冲；之后才允许执行首项算法。 */
void pc_test_chip_info_sent(void);

/* 完整010F进入TCP发送缓冲后，才允许推进坐标。 */
void pc_test_shmoo_point_sent(void);

/* 断线保留普通整轮及FUNC/PARA结果；SLT、独立Shmoo和停止应答仍按原连接收尾。 */
void pc_test_service_disconnected(void);

/* 0104：BUSINESS_OK表示开始停止；否则返回业务错误。仅TCP上下文调用，无需先0106。
 * 不等待RK/EDK回应，沿用既有下电；真实OFF及队列/串口清理后才由poll报completed。
 * 废弃当前未交付结果，保留整轮；失败保留占用，可再次0104重试，不跨连接补响应。 */
business_error_t pc_test_service_stop(void);

/* 人工强制下电可加入已在途的停止。保留整轮，完成或失败只通知请求调试端。 */
business_error_t pc_test_service_stop_console(void);

/* 调试口在已启动且空闲的RK上执行一项FUNC，不建立PC整轮或采样。BUSINESS_OK表示已入队，
 * 其它返回值为业务错误；终态由TCP任务轮询后交给原调试端。 */
business_error_t pc_test_service_start_console_func(const char *name);

/* 010C关站结束当前整轮；加入在途0104或发起同一停机流程，结算时通知站点服务。 */
void pc_test_service_stop_site(void);

/** 仅TCP上下文处理B2模式通知时调用：mask位0..2，modes为对应0常温/1高温。
 * DDR轮内按位0/1更新两颗DDR灯，1为高温闪烁、0为灭灯；位2校验后不驱动eMCP灯。
 * 1成功（含轮外无操作），0输入非法/灯驱动未就绪；不控温、不修改算法状态。
 */
int pc_test_round_update_modes(uint8_t mask, const uint8_t modes[3]);

#endif
