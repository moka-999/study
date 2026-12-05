#include "test_execution.h"
#include "pc_command.h"
#include "pc_result_delivery.h"
#include "pc_site_control.h"

#include "handoff_mcu.h"
#include "test_trace.h"
#include "protocol_trace.h"
#include "rk_ddr_capacity.h"
#include "pc_tester_info.h"
#include "pc_power_service.h"
#include "rk_execution.h"
#include "rk_task_control.h"
#include "test_board.h"
#include "app_clock.h"
#include "b2_service.h"
#include "monitor_task.h"
#include "hal_if.h"
#include "log_console.h"
#include <string.h>
#include <stdio.h>


/* PC命令、算法类别和结果通道在同一表中绑定，避免IDD从FUNC入口误下发。
 * FUNC等待RK最终结果；PARA由RK任务完成进入、5s采集及退出后交付冻结统计。
 */
typedef struct {
    uint16_t start_command;
    uint16_t result_command;
    rk_command_category_t category;
    const char *algorithm_type;
} pc_rk_test_kind_t;
static const pc_rk_test_kind_t s_rk_test_kinds[] = {
    {PC_COMMAND_START_TEST, PC_COMMAND_TEST_RESULT_REPORT, RK_COMMAND_CATEGORY_FUNCTIONAL, "functional"},
    {PC_COMMAND_PARA_START, PC_COMMAND_PARA_RESULT, RK_COMMAND_CATEGORY_PARAMETRIC, "parametric"},
};
static const pc_rk_test_kind_t s_shmoo_kind = {
    PC_COMMAND_SHMOO_START, PC_COMMAND_SHMOO_RESULT, RK_COMMAND_CATEGORY_FUNCTIONAL, "functional"
};

/* 扫描只保存当前点；WAIT_TX防止TCP拥塞或组包重试时提前切换供电。 */
static struct {
    enum { SHMOO_IDLE, SHMOO_NEXT, SHMOO_EXECUTING, SHMOO_WAIT_OFF, SHMOO_RESULT,
           SHMOO_WAIT_TX, SHMOO_ABORTED } phase;
    pc_shmoo_plan_t plan;
    uint64_t completed_points; /* 已生成结果的坐标数，TCP组包重试不重复计数。 */
    uint8_t failed_mask;
    business_error_t error;
} s_shmoo;

static const pc_rk_test_kind_t *find_test_kind(uint16_t command)
{
    for (size_t i = 0U; i < sizeof(s_rk_test_kinds) / sizeof(s_rk_test_kinds[0]); ++i)
        if (s_rk_test_kinds[i].start_command == command) return &s_rk_test_kinds[i];
    return NULL;
}

/* 唯一TCP任务保存同一台上位机的整轮。FUNC/PARA结果可由重连后的8888领取。 */
static struct {
    uint32_t cookie;
    test_phase_t phase;
    test_kind_t type;
    uint32_t index;
    const char *name;           /* 来自RK只读算法表，不借用已经释放的JSON。 */
    char site_id[16];           /* 受理时固定B2配置的槽位；未配置则使用W25测试标签。 */
    uint8_t owner_connected;    /* 业务仍需回PC，普通整轮重连时保留；调试口自管应答。 */
    uint8_t discarded;          /* 显式停测，或独立SLT/Shmoo被原连接放弃。 */
    uint8_t slt_cancelled;       /* 尚未进入EDK便撤销预约，收尾无需等待EDK RELEASE。 */
    enum { SLT_WAIT_RELEASE, SLT_WAIT_OFF, SLT_WAIT_CLEANUP } slt_shutdown;
    business_error_t slt_error; /* 收尾失败保留busy，不自动重新断电。 */
    uint8_t slt_error_reported;
    rk_request_t pending;       /* 只保存值，不借用已释放的JSON字符串。 */
    enum { DELIVERY_NONE, DELIVERY_RK, DELIVERY_TRAINING_FAILED } delivery_pending;
    bool measurement_frozen;
    rk_response_t delivery;    /* 固定一份结果副本；内存不足时不再消费后续恢复事件。 */
    pc_timing_parameters_t timing;
    uint8_t timing_cursor, timing_inflight;
    uint8_t check_frequency_tx, ready_required, report_prepared;
    uint32_t startup_since_ms;
    uint32_t accepted_ms;       /* IDD从0108受理至领取RK结果，含准备阶段，不含等待重连。 */
    bool offline_prepare_pending; /* 重连时先回复准备结果，再交付算法结果。 */
    business_error_t offline_prepare_error;
} s_test;
static const pc_rk_test_kind_t *current_channel(void)
{
    if (s_test.type == TEST_SHMOO) return &s_shmoo_kind;
    return &s_rk_test_kinds[s_test.type == TEST_PARA ? 1 : 0];
}

static void transition(test_phase_t next)
{
    s_test.phase = next;
}

static void begin_execution(test_kind_t kind, test_phase_t phase, uint32_t cookie)
{
    memset(&s_test, 0, sizeof(s_test));
    s_test.type = kind;
    s_test.cookie = cookie;
    transition(phase);
}

test_kind_t test_execution_kind(void)
{
    return s_test.phase == TEST_IDLE ? TEST_NONE : s_test.type;
}
test_phase_t test_execution_phase(void)
{
    return s_test.phase;
}
uint32_t test_execution_cookie(void)
{
    return s_test.cookie;
}

static uint8_t s_round_active; /* 由0106开始，普通FUNC/PARA跨8888连接保留。 */
static bool s_round_offline;
static enum {
    CHIP_INFO_WAIT_BOOT, CHIP_INFO_WAIT_POWER_ON, CHIP_INFO_WAIT_LOG, CHIP_INFO_SENDING, CHIP_INFO_SENT
} s_chip_info_state;
static uint32_t s_chip_info_start_ms;
/* 同一次停机可来自多个入口；串口和网络调试口的终态只交给发起端。 */
typedef enum { STOP_FOR_SITE = 0, STOP_FOR_TEST = 1, STOP_FOR_ROUND = 2, STOP_FOR_CONSOLE = 4 } stop_owner_t;
static business_error_t begin_stop(stop_owner_t owner);
static struct {
    uint8_t replies, power_done, reported;
    uint32_t cleanup_since_ms;
    business_error_t error;
} s_stop;
#define PC_STOP_CLEANUP_TIMEOUT_MS 3000U
static int64_t s_last_frequency = -1; /* 最近受理的完整启动目标；物理就绪仍由电源服务确认。 */
#define PC_CONFIG_STARTUP_TIMEOUT_MS 60000U

/* 断线或停机后不再启动下一点；已提交的电源/RK动作仍由原有状态机回收。 */
static void discard_shmoo(void)
{
    if (s_shmoo.phase != SHMOO_IDLE && s_shmoo.phase != SHMOO_EXECUTING) transition(TEST_IDLE);
    s_shmoo.phase = SHMOO_IDLE;
}

/* 空普通时序的SLT可能先报completed再收到DDR查询；仅断线时保留在途启动目标。 */
static int slt_keeps_boot_frequency(void)
{
    return s_test.phase != TEST_IDLE && s_test.type == TEST_SLT && s_test.phase != TEST_PREPARING &&
           s_test.phase != TEST_CONFIGURING;
}

static test_output_t command_reply(uint16_t command, test_status_t status, business_error_t error,
                                   const uint32_t *index, const test_sink_t *sink)
{
    return sink ? sink->command(sink->context, command, status, error, index) : TEST_OUTPUT_ERROR;
}

/* 0106 本身不上电。复用已启动的 RK 时，从首项受理起等日志；冷启动另等本次上电。 */
static void select_chip_info_boot(bool cold_boot, uint32_t accepted_ms)
{
    if (s_chip_info_state >= CHIP_INFO_SENDING) return;
    s_chip_info_start_ms = accepted_ms;
    if (cold_boot) {
        s_chip_info_state = CHIP_INFO_WAIT_POWER_ON;
        rk_ddr_capacity_expect_cold_boot();
    } else {
        s_chip_info_state = CHIP_INFO_WAIT_LOG;
        rk_ddr_capacity_use_running_boot();
    }
}

static int poll_chip_info(const test_sink_t *sink)
{
    if (!s_round_active || s_chip_info_state >= CHIP_INFO_SENDING) return 0;
    if (s_chip_info_state == CHIP_INFO_WAIT_POWER_ON) {
        const pc_power_diagnostic_t *power = pc_power_service_diagnostic();
        /* 电源每推进一步就会轮询本服务，包括 sink 为空的后台轮询。 */
        if (power->phase == PC_POWER_WAIT_ON) s_chip_info_start_ms = power->phase_since_ms;
        else if (s_test.phase == TEST_PREPARING && !power->error) return 0;
        /* 上电前发生错误或停测时保留受理时间，使缺日志的该轮仍有截止时间。 */
        s_chip_info_state = CHIP_INFO_WAIT_LOG;
    }
    if (!sink) return 0;
    bool expired =
        s_chip_info_state == CHIP_INFO_WAIT_LOG && app_now_ms() - s_chip_info_start_ms >= test_chip_info_timeout_ms;
    rk_ddr_chip_t chips[RK_DDR_MIRROR_COUNT];
    if (!rk_ddr_capacity_take_chip_info(expired, chips)) return 0;

    int ready = sink->chips(sink->context, chips);
    if (ready != TEST_OUTPUT_READY) return 0;
    s_chip_info_state = CHIP_INFO_SENDING;
    return ready;
}

void pc_test_chip_info_sent(void)
{
    if (s_round_active && s_chip_info_state == CHIP_INFO_SENDING) s_chip_info_state = CHIP_INFO_SENT;
}

static int command_status_response(uint16_t command, uint32_t index, test_status_t status, business_error_t error,
                                   const test_sink_t *sink)
{
    return command_reply(command, status, error, &index, sink);
}

static int slt_status_response(test_status_t status, business_error_t error, const test_sink_t *sink)
{
    return command_reply(PC_COMMAND_SLT_START, status, error, NULL, sink);
}

int pc_test_round_update_modes(uint8_t mask, const uint8_t modes[3])
{
    return test_board_update_modes(s_round_active, mask, modes);
}

/* 正式B2配置的槽位与IP配对；尚未配置时保留FRU本地测试标签，不改持久化记录。 */
static void save_site_id(const char *fru_site)
{
    uint8_t site = b2_service_site_id();
    if (site) (void)snprintf(s_test.site_id, sizeof(s_test.site_id), "%u", (unsigned int)site);
    else memcpy(s_test.site_id, fru_site, sizeof(s_test.site_id));
}

test_output_t test_round_begin(const test_sink_t *sink)
{
    business_error_t error = BUSINESS_OK;
    if (s_round_active || pc_test_service_busy() || pc_power_service_busy() || handoff_mcu_busy())
        error = BUSINESS_BUSY;
    int result = command_reply(PC_COMMAND_ROUND_BEGIN, error ? TEST_FAILED : TEST_COMPLETED, error, NULL, sink);
    if (error || result != TEST_OUTPUT_READY) return result;
    if (!test_board_round_lights(0U, 1))
        return command_reply(PC_COMMAND_ROUND_BEGIN, TEST_FAILED, BUSINESS_EXECUTION_FAILED, NULL, sink);
    s_round_active = 1U;
    s_round_offline = false;
    s_chip_info_state = CHIP_INFO_WAIT_BOOT;
    rk_ddr_capacity_round_begin();
    return result;
}

test_output_t test_round_end(uint32_t failed_mask, const test_sink_t *sink)
{
    business_error_t error = BUSINESS_OK;
    if (failed_mask >> B2_MIRROR_COUNT) error = BUSINESS_INVALID_ARGUMENT;
    else if (!s_round_active) error = BUSINESS_INVALID_STATE;
    int result = command_reply(PC_COMMAND_ROUND_END, error ? TEST_FAILED : TEST_COMPLETED, error, NULL, sink);
    if (error || result != TEST_OUTPUT_READY) return result;
    if (!test_board_round_lights(failed_mask, 0))
        return command_reply(PC_COMMAND_ROUND_END, TEST_FAILED, BUSINESS_EXECUTION_FAILED, NULL, sink);
    /* 已掉电且业务空闲时可直接完成；其余情况把启动、算法或SLT交给同一停机流程。 */
    int stopping = s_test.phase != TEST_IDLE || pc_power_service_busy() || handoff_mcu_busy() ||
                   pwr_ctrl_get_state() != PWR_CTRL_STATE_OFF;
    if (stopping) {
        error = begin_stop(STOP_FOR_ROUND);
        if (error) {
            (void)test_board_round_lights(0U, 1);
            return command_reply(PC_COMMAND_ROUND_END, TEST_FAILED, error, NULL, sink);
        }
    } else pc_result_cancel();
    s_round_active = 0U;
    rk_ddr_capacity_round_end(true);
    return stopping ? TEST_NO_OUTPUT : result;
}

static int status_response(uint16_t command, uint32_t index, business_error_t error, const test_sink_t *sink)
{
    return command_status_response(command, index, error ? TEST_FAILED : TEST_ACCEPTED, error, sink);
}

int pc_test_service_busy(void)
{
    return s_test.phase != TEST_IDLE;
}

int pc_test_maintenance_busy(void)
{
    return s_round_active || s_shmoo.phase != SHMOO_IDLE || s_test.phase != TEST_IDLE;
}

/* 阶段取自当前状态机；仅在等待FUNC结果时读取该令牌的RK进度。 */
static const char *test_phase(void)
{
    if (s_test.phase == TEST_STOPPING) return s_stop.error ? "stopFailed" : "stopping";
    if (s_test.phase == TEST_IDLE) return "idle";
    switch (s_shmoo.phase) {
    case SHMOO_NEXT: return "nextPoint";
    case SHMOO_WAIT_OFF: return "powerOff";
    case SHMOO_RESULT:
    case SHMOO_WAIT_TX: return "reportPoint";
    case SHMOO_ABORTED: return "aborted";
    default: break;
    }
    if (s_test.phase == TEST_PREPARING)
        return pc_power_service_diagnostic()->phase == PC_POWER_WAIT_RK_READY ? "waitRkReady" : "preparePower";
    if (s_test.phase == TEST_CONFIGURING) return s_test.ready_required ? "waitRkReady" : "configure";
    if (s_test.type == TEST_SLT) {
        if (s_test.slt_error) return "sltFailed";
        return s_test.slt_shutdown != SLT_WAIT_RELEASE ? "powerOff" : "waitRelease";
    }
    if (s_test.phase == TEST_REPORTING) return "reportResult";
    if (s_test.phase == TEST_WAIT_RECOVERY) return "waitRecovery";
    return "running";
}

void pc_test_format_status(char *out, size_t capacity)
{
    const char *round = s_round_active ? "active" : "idle";
    const char *phase = test_phase();
    if (s_test.phase == TEST_IDLE || s_test.phase == TEST_STOPPING) {
        (void)snprintf(out, capacity, "[test] round=%s phase=%s\r\n", round, phase);
        return;
    }

    const int shmoo = s_shmoo.phase != SHMOO_IDLE;
    const char *type = s_test.type == TEST_SLT ? "slt" : shmoo ? "shmoo" : current_channel()->algorithm_type;
    char progress[6] = "--";
    if (s_test.type != TEST_SLT && s_test.type != TEST_PARA && s_test.phase != TEST_CONFIGURING &&
        s_test.phase != TEST_PREPARING && (!shmoo || s_shmoo.phase == SHMOO_EXECUTING)) {
        int percent = rk_link_progress_percent(s_test.cookie, s_test.pending.command_id);
        if (percent >= 0) (void)snprintf(progress, sizeof(progress), "%u%%", (unsigned)(uint8_t)percent);
    }
    int n = snprintf(out, capacity, "[test] round=%s type=%s algorithm=%s phase=%s progress=%s",
                     round, type, s_test.name, phase, progress);
    if (n < 0 || (size_t)n >= capacity) return;
    if (!shmoo) {
        (void)snprintf(out + n, capacity - (size_t)n, "\r\n");
        return;
    }

    /* 坐标均为精确整数。超大网格仍可逐点扫描，总点数超出u64时显示下界。 */
    char values[PC_SHMOO_MAX_AXES][TRACE_U64_TEXT_SIZE], completed[TRACE_U64_TEXT_SIZE], total[TRACE_U64_TEXT_SIZE];
    const char *coordinates[PC_SHMOO_MAX_AXES] = {"", "", ""};
    uint64_t count = 1U;
    for (unsigned i = 0; i < s_shmoo.plan.axis_count; ++i) {
        const pc_shmoo_axis_t *axis = &s_shmoo.plan.axes[i];
        uint64_t points = (axis->max - axis->min) / axis->step + 1U;
        count = count > UINT64_MAX / points ? 0U : count * points;
        int64_t value = pc_shmoo_axis_value(axis);
        coordinates[i] = value < 0 ? "-1" : trace_u64((uint64_t)value, values[i]);
    }
    (void)snprintf(out + n, capacity - (size_t)n, " completedPoints=%s/%s x=%s y=%s%s%s\r\n",
                   trace_u64(s_shmoo.completed_points, completed),
                   count ? trace_u64(count, total) : ">18446744073709551615",
                   coordinates[0], coordinates[1], s_shmoo.plan.axis_count == 3U ? " z=" : "", coordinates[2]);
}

/* 在真正投递算法之前才开启采样统计；队列失败时收回窗口，不自动重发。 */
static business_error_t queue_test(const rk_request_t *request, int collect_measurements)
{
    const rk_command_descriptor_t *descriptor = rk_command_find_by_id(request->command_id);
    int functional = collect_measurements && descriptor != NULL && descriptor->category == RK_COMMAND_CATEGORY_FUNCTIONAL;
    /* 在开启统计或投递前固定本项系数，也覆盖调试口 func 和 PARA 进入命令。 */
    monitor_voltage_cal_freeze(1);
    if (functional) {
        int measuring = monitor_idd_start(INT32_MAX, 1U);
        if (measuring != IF_OK) return measuring == IF_TIMEOUT ? BUSINESS_BUSY : BUSINESS_NOT_READY;
    }
    int queued = rk_link_request(request);
    if (queued != 0) {
        if (functional) monitor_idd_cancel();
        return queued == -2 ? BUSINESS_BUSY : BUSINESS_NOT_READY;
    }
    return BUSINESS_OK;
}

business_error_t pc_test_service_start_console_func(const char *name)
{
    if (!pc_site_enabled()) return BUSINESS_SITE_DISABLED;
    const rk_command_descriptor_t *algorithm = rk_command_find_by_name(name);
    if (!algorithm || algorithm->category != RK_COMMAND_CATEGORY_FUNCTIONAL) return BUSINESS_NOT_SUPPORTED;
    if (s_round_active || s_test.phase != TEST_IDLE || pc_power_service_busy() || handoff_mcu_busy() ||
        rk_task_set_pending() || rk_timing_readback_busy())
        return BUSINESS_BUSY;
    if (pwr_ctrl_get_state() != PWR_CTRL_STATE_ON) return BUSINESS_POWER_OFF;
    if (!rk_timing_startup_ready()) return BUSINESS_NOT_READY;

    uint32_t cookie = s_test.cookie + 1U;
    if (!cookie) ++cookie;
    rk_request_t request = {.command_id = algorithm->command_id, .cookie = cookie};
    business_error_t error = queue_test(&request, 0);
    if (error) return error;
    begin_execution(TEST_CONSOLE, TEST_RUNNING, cookie);
    s_test.pending = request;
    s_test.name = algorithm->name;

    return BUSINESS_OK;
}

/* 只结算这次手动算法；调试端自行核对会话代次并复制整条文本。 */
static void finish_console_func(const char *summary)
{
    char text[160];
    (void)snprintf(text, sizeof(text), "[func] %s %s\r\n", s_test.name, summary);
    log_console_complete_func(text);
}

/* 一次只投递一个时序值；RK任务报告SENT后再投下一项，全部发送后才启动算法。 */
static business_error_t queue_timing(const pc_timing_parameters_t *timing, uint8_t *cursor, uint32_t cookie)
{
    unsigned i = *cursor;
    while (i < PC_TIMING_PARAMETER_COUNT && !(timing->present & (1U << i))) ++i;
    if (i == PC_TIMING_PARAMETER_COUNT) {
        *cursor = (uint8_t)i;
        return BUSINESS_OK;
    }
    rk_request_t request = {pc_timing_command(i), cookie, 0U, timing->values[i]};
    int result = rk_link_request(&request);
    if (result) return result == -2 ? BUSINESS_BUSY : BUSINESS_NOT_READY;
    *cursor = (uint8_t)(i + 1U);
    return BUSINESS_OK;
}

test_output_t test_start(uint16_t request_command, const test_start_request_t *start, const test_sink_t *sink)
{
    const pc_rk_test_kind_t *kind = find_test_kind(request_command);
    if (!kind || !start || !sink) return TEST_OUTPUT_ERROR;
    if (handoff_mcu_busy()) return status_response(request_command, start->index, BUSINESS_BUSY, sink);
    if (s_test.phase != TEST_IDLE || pc_power_service_busy())
        return status_response(request_command, start->index, BUSINESS_BUSY, sink);
    if (!s_round_active) return status_response(request_command, start->index, BUSINESS_INVALID_STATE, sink);

    /* 用户确认RK测试程序已就绪，但仍要求MCU真实电源状态为ON。
     * 不改Boot/电压，也不把心跳或ON状态当作自动DDR-ready确认。
     */
    if (start->external_ready && pwr_ctrl_get_state() != PWR_CTRL_STATE_ON)
        return status_response(request_command, start->index, BUSINESS_NOT_READY, sink);
    if (start->kind != (kind->category == RK_COMMAND_CATEGORY_FUNCTIONAL ? TEST_FUNC : TEST_PARA))
        return status_response(request_command, start->index, BUSINESS_NOT_SUPPORTED, sink);
    const rk_command_descriptor_t *algorithm = rk_command_find_by_name(start->name);
    if (!algorithm || algorithm->category != kind->category)
        return status_response(request_command, start->index, BUSINESS_NOT_SUPPORTED, sink);
    pc_timing_parameters_t rk_timing = test_board_timing(&start->timing);
    /* 外部模式不重新训练；仅在Freq开关启用时拒绝非负启动频率。 */
    if (start->external_ready && rk_timing.frequency >= 0)
        return status_response(request_command, start->index, BUSINESS_INVALID_STATE, sink);
    fru_info_t fru;
    if (pc_tester_info_load(&fru) != 0)
        return status_response(request_command, start->index, BUSINESS_FLASH_ERROR, sink);

    /* 先保证受理应答能组出，再投递命令；内存分配失败不能偷偷启动RK。 */
    int result = status_response(request_command, start->index, BUSINESS_OK, sink);
    if (result != TEST_OUTPUT_READY) return result;
    /* 先复制再产生任何硬件/队列副作用；输入JSON返回后会释放，不能保存借用指针。 */
    uint32_t accepted_ms = app_now_ms();
    uint32_t cookie = s_test.cookie + 1U;
    if (!cookie) ++cookie;
    rk_request_t request = {algorithm->command_id, cookie, start->timeout_ms, 0U};
    business_error_t error = BUSINESS_OK;
    uint8_t preparing = 0U, cursor = 0U, inflight = 0U, booting = 0U;
    uint8_t algorithm_queued = 0U;
    if (!start->external_ready) {
        pc_power_target_t target = start->power;
        target.timing_writes_pending = rk_timing.present != 0U;
        error = pc_power_service_start(PC_POWER_PREPARE_TEST, &target,
                                       start->reboot || rk_timing.frequency != s_last_frequency);
        preparing = error == BUSINESS_OK;
        booting = preparing && pc_power_service_diagnostic()->phase != PC_POWER_DONE;
    } else {
        if (rk_timing.present) {
            error = queue_timing(&rk_timing, &cursor, cookie);
            inflight = error == BUSINESS_OK;
        } else if (s_chip_info_state == CHIP_INFO_SENT && !rk_timing_readback_busy()) {
            error = queue_test(&request, 1);
            algorithm_queued = error == BUSINESS_OK;
        }
    }
    if (error) {
        return status_response(request_command, start->index, error, sink);
    }
    select_chip_info_boot(booting, accepted_ms);
    begin_execution(start->kind,
                    preparing          ? TEST_PREPARING
                    : algorithm_queued ? TEST_RUNNING
                                       : TEST_CONFIGURING,
                    request.cookie);
    s_test.index = start->index;
    s_test.name = algorithm->name;
    s_test.accepted_ms = accepted_ms;
    save_site_id(fru.site_label);
    s_test.site_id[sizeof(s_test.site_id) - 1U] = '\0';
    s_test.owner_connected = 1U;
    s_test.pending = request;
    s_test.timing = rk_timing;
    s_test.timing_cursor = cursor;
    s_test.timing_inflight = inflight;
    s_test.report_prepared = preparing;
    s_test.check_frequency_tx = booting && rk_timing.frequency >= 0;
    if (!start->external_ready) s_last_frequency = rk_timing.frequency;
    if (booting) rk_link_frequency_begin(cookie, rk_timing.frequency);
    return TEST_OUTPUT_READY;
}

/* 每点从计划基准重新覆盖轴值，用新的cookie强制冷启动及频率查询窗口。 */
static business_error_t start_shmoo_point(void)
{
    pc_power_target_t target = {
        .memory_type = s_shmoo.plan.memory_type, .boot_mode = BOOT_MODE_FSPI_M1
    };
    const int16_t nominal[DDR_RAIL_COUNT] = {0};
    if (ddr_power_build_step_targets(target.memory_type, nominal, target.mv) != IF_OK) return BUSINESS_INVALID_ARGUMENT;
    pc_timing_parameters_t timing = {.frequency = -1};
    pc_shmoo_apply(&s_shmoo.plan, &target, &timing);
    target.timing_writes_pending = timing.present != 0U;
    business_error_t error = pc_power_service_start(PC_POWER_PREPARE_TEST, &target, 1U);
    if (error) return error;
    uint32_t cookie = s_test.cookie + 1U;
    begin_execution(TEST_SHMOO, TEST_PREPARING, cookie ? cookie : 1U);
    s_test.name = s_shmoo.plan.algorithm->name;
    s_test.pending.command_id = s_shmoo.plan.algorithm->command_id;
    s_test.pending.cookie = s_test.cookie;
    s_test.owner_connected = 1U;
    s_test.timing = timing;
    s_test.timing_cursor = s_test.timing_inflight = s_test.ready_required = 0U;
    s_test.report_prepared = 0U;
    s_test.check_frequency_tx = 0U;
    s_test.accepted_ms = app_now_ms();
    s_last_frequency = timing.frequency;
    s_shmoo.phase = SHMOO_EXECUTING;
    return BUSINESS_OK;
}

test_output_t test_shmoo_start(const pc_shmoo_plan_t *plan, business_error_t parse_error, const test_sink_t *sink)
{
    if ((!plan && !parse_error) || !sink) return TEST_OUTPUT_ERROR;
    business_error_t error = BUSINESS_OK;
    if (s_round_active || pc_test_service_busy() || pc_power_service_busy() || handoff_mcu_busy())
        error = BUSINESS_BUSY;
    else error = parse_error;
    int ready = command_reply(PC_COMMAND_SHMOO_START, error ? TEST_FAILED : TEST_ACCEPTED, error, NULL, sink);
    if (error || ready != TEST_OUTPUT_READY) return ready;

    /* 扫描点之间也保持冻结，避免用极限电压进行板级标定。 */
    monitor_voltage_cal_freeze(1);
    memset(&s_shmoo, 0, sizeof(s_shmoo));
    s_shmoo.plan = *plan;
    error = start_shmoo_point();
    if (error) return command_reply(PC_COMMAND_SHMOO_START, TEST_FAILED, error, NULL, sink);
    return ready;
}

/* TCP任务只在完整010F入发送缓冲后调用；最后一点也持有占用直至此处。 */
void pc_test_shmoo_point_sent(void)
{
    if (s_shmoo.phase != SHMOO_WAIT_TX) return;
    if (pc_shmoo_is_last(&s_shmoo.plan)) {
        s_shmoo.phase = SHMOO_IDLE;
        transition(TEST_IDLE);
        s_test.owner_connected = 0U;
    } else {
        pc_shmoo_advance(&s_shmoo.plan);
        s_shmoo.phase = SHMOO_NEXT;
    }
}

static void set_shmoo_result(uint8_t failed_mask)
{
    if (s_shmoo.completed_points < UINT64_MAX) ++s_shmoo.completed_points;
    transition(TEST_REPORTING);
    s_shmoo.failed_mask = failed_mask;
    s_shmoo.phase = SHMOO_RESULT;
    if (pc_shmoo_is_last(&s_shmoo.plan)) {
        /* 末点先关RK，保留坐标和两颗结果，直至电源服务确认OFF。 */
        s_shmoo.error = pc_power_service_start(PC_POWER_OFF, NULL, 0U);
        s_shmoo.phase = s_shmoo.error ? SHMOO_ABORTED : SHMOO_WAIT_OFF;
    }
}

/* 不分配整张网格；内存暂时不足时保留当前点，既不重测也不漏发。 */
static int poll_shmoo(const test_sink_t *sink)
{
    if (s_shmoo.phase == SHMOO_WAIT_OFF) {
        if (!pc_power_service_take(PC_POWER_OFF, &s_shmoo.error)) return 0;
        s_shmoo.phase = s_shmoo.error ? SHMOO_ABORTED : SHMOO_RESULT;
    }
    if (!s_test.owner_connected) {
        discard_shmoo();
        return 0;
    }
    if (s_shmoo.phase == SHMOO_NEXT) {
        s_shmoo.error = start_shmoo_point();
        if (!s_shmoo.error) return 0;
        s_shmoo.phase = SHMOO_ABORTED;
    }
    if (s_shmoo.phase == SHMOO_ABORTED) {
        int ready = command_reply(PC_COMMAND_SHMOO_START, TEST_FAILED, s_shmoo.error, NULL, sink);
        if (ready != TEST_OUTPUT_READY) return 0;
        s_shmoo.phase = SHMOO_IDLE;
        transition(TEST_IDLE);
        s_test.owner_connected = 0U;
        return ready;
    }
    if (s_shmoo.phase != SHMOO_RESULT) return 0;
    int ready = sink->point(sink->context, &s_shmoo.plan, s_shmoo.failed_mask);
    if (ready != TEST_OUTPUT_READY) return 0;
    s_shmoo.phase = SHMOO_WAIT_TX;
    return ready;
}

test_output_t test_slt_start(const test_start_request_t *start, const test_sink_t *sink)
{
    if (!start || start->kind != TEST_SLT || !sink) return TEST_OUTPUT_ERROR;
    if (handoff_mcu_busy()) return slt_status_response(TEST_FAILED, BUSINESS_BUSY, sink);
    if (s_test.phase != TEST_IDLE || pc_power_service_busy())
        return slt_status_response(TEST_FAILED, BUSINESS_BUSY, sink);
    if (!s_round_active) return slt_status_response(TEST_FAILED, BUSINESS_INVALID_STATE, sink);
    /* 正式PC流程必须保持原连接；独占IP模式仅供串口调试。 */
    if (!test_slt_supported) return slt_status_response(TEST_FAILED, BUSINESS_NOT_SUPPORTED, sink);
    pc_timing_parameters_t rk_timing = test_board_timing(&start->timing);
    fru_info_t fru;
    if (pc_tester_info_load(&fru) != 0) return slt_status_response(TEST_FAILED, BUSINESS_FLASH_ERROR, sink);
    int result = slt_status_response(TEST_ACCEPTED, BUSINESS_OK, sink);
    if (result != TEST_OUTPUT_READY) return result;
    uint32_t cookie = s_test.cookie + 1U;
    if (!cookie) ++cookie;
    pc_power_target_t target = start->power;
    target.timing_writes_pending = rk_timing.present != 0U;
    if (!handoff_slt_begin(cookie)) {
        return slt_status_response(TEST_FAILED, BUSINESS_BUSY, sink);
    }
    monitor_voltage_cal_freeze(1);
    business_error_t error = pc_power_service_start(PC_POWER_PREPARE_SLT, &target, start->reboot);
    if (error) {
        (void)handoff_slt_cancel(cookie);
        return slt_status_response(TEST_FAILED, error, sink);
    }
    begin_execution(TEST_SLT, TEST_PREPARING, cookie);
    s_test.name = "memtest86";
    save_site_id(fru.site_label);
    s_test.site_id[sizeof(s_test.site_id) - 1U] = '\0';
    s_test.owner_connected = 1U;
    select_chip_info_boot(true, app_now_ms());
    s_test.timing = rk_timing;
    s_test.timing_cursor = s_test.timing_inflight = 0U;
    s_test.report_prepared = 1U;
    s_test.check_frequency_tx = rk_timing.frequency >= 0;
    s_test.ready_required = rk_timing.present != 0U;
    s_last_frequency = rk_timing.frequency;
    rk_link_frequency_begin(cookie, rk_timing.frequency);
    if (s_test.ready_required) (void)rk_link_ready_begin(cookie);
    return result;
}

/* 只由原测试服务消费内部OFF结果；串口命令和PC电源命令不参与此流程。
 * RELEASED表示EDK最终OK已实际发完，避免PC先收到XML便切断后续HTML上传。
 */
static int poll_slt_completion(const test_sink_t *sink)
{
    handoff_slt_status_t status = handoff_slt_status(s_test.cookie);
    if (!s_test.slt_error && !s_test.slt_cancelled && status == HANDOFF_SLT_FAILED) {
        s_test.slt_error = BUSINESS_EXECUTION_FAILED;
    }
    if (!s_test.slt_error && !s_test.slt_cancelled && s_test.slt_shutdown == SLT_WAIT_RELEASE &&
        status == HANDOFF_SLT_OFF_READY) {
        s_test.slt_error = BUSINESS_POWER_OFF;
    }
    if (!s_test.slt_error && s_test.slt_shutdown == SLT_WAIT_RELEASE &&
        (status == HANDOFF_SLT_RELEASED || s_test.slt_cancelled)) {
        s_test.slt_error = pc_power_service_start(PC_POWER_OFF, NULL, 0U);
        if (!s_test.slt_error) s_test.slt_shutdown = SLT_WAIT_OFF;
    }
    if (!s_test.slt_error && s_test.slt_shutdown == SLT_WAIT_OFF) {
        business_error_t error = BUSINESS_OK;
        if (pc_power_service_take(PC_POWER_OFF, &error)) {
            s_test.slt_error = error;
            if (!error) s_test.slt_shutdown = SLT_WAIT_CLEANUP;
        }
    }
    if (s_test.slt_error) {
        if (!s_test.owner_connected || s_test.slt_error_reported) return 0;
        int result = slt_status_response(TEST_FAILED, s_test.slt_error, sink);
        if (result == TEST_OUTPUT_READY) s_test.slt_error_reported = 1U;
        return result;
    }
    /* 已取消且从未进入EDK时无需会话状态；两种路径均要求真实OFF及协议恢复。 */
    if (s_test.slt_shutdown != SLT_WAIT_CLEANUP || pwr_ctrl_get_state() != PWR_CTRL_STATE_OFF || handoff_mcu_busy() ||
        (!s_test.slt_cancelled && status != HANDOFF_SLT_OFF_READY)) {
        return 0;
    }
    rk_link_frequency_end(s_test.cookie);
    transition(TEST_IDLE);
    s_test.owner_connected = 0U;
    /* RELEASE只释放执行占用；不新增PC完成通知，最终灯态仍由0107决定。 */
    return TEST_NO_OUTPUT;
}

/* 启动/发送错误是业务失败，不伪造芯片FAIL。部分已发送设置不回滚、不自动重发。 */
static int preparation_failed(business_error_t error, const test_sink_t *sink)
{
    /* 设置中途失败时，此次启动不会再写时序，仍可记录RK当前实际值。 */
    rk_timing_readback_settings_done();
    if (s_test.check_frequency_tx) pc_power_service_invalidate();
    rk_link_frequency_end(s_test.cookie);
    if (s_shmoo.phase == SHMOO_EXECUTING) {
        s_test.timing_inflight = 0U;
        transition(TEST_REPORTING);
        s_shmoo.error = error;
        s_shmoo.phase = SHMOO_ABORTED;
        return poll_shmoo(sink);
    }
    /* 尚未进入EDK才可撤销自动预约；已经运行则保留占用等待RELEASE。 */
    bool keep_slt = false;
    if (s_test.type == TEST_SLT) {
        s_test.slt_cancelled = handoff_slt_cancel(s_test.cookie) != 0;
        keep_slt = !s_test.slt_cancelled;
    }
    s_test.timing_inflight = 0U;
    transition(keep_slt ? TEST_RUNNING : TEST_IDLE);
    if (!s_test.owner_connected || s_test.discarded) return 0;
    if (!sink) {
        s_test.offline_prepare_pending = true;
        s_test.offline_prepare_error = error;
        transition(TEST_REPORTING);
        return 0;
    }
    return s_test.type == TEST_SLT ? slt_status_response(TEST_FAILED, error, sink)
                                   : status_response(current_channel()->start_command, s_test.index, error, sink);
}

/* 只等待本地发送事件，忽略RK尚未定义的设置回包；不把进度或错误算法结果当成功ACK。 */
static int poll_preparation(const test_sink_t *sink)
{
    business_error_t error = BUSINESS_OK;
    if (s_test.phase == TEST_PREPARING) {
        if (!pc_power_service_take(s_test.type == TEST_SLT ? PC_POWER_PREPARE_SLT : PC_POWER_PREPARE_TEST, &error))
            return 0;
        /* 扫描点总是冷启动；其临时时序不可被后续reboot=false的普通测试当作已有配置。 */
        if (s_test.type == TEST_SHMOO) pc_power_service_invalidate();
        /* 启动心跳超时且电源编排已确认OFF，才按训练失败上报；此时算法尚未投递。 */
        if (error == BUSINESS_TIMEOUT && s_test.type != TEST_SLT &&
            pc_power_service_diagnostic()->failed_phase == PC_POWER_WAIT_RK_READY) {
            rk_timing_readback_settings_done();
            rk_link_frequency_end(s_test.cookie);
            transition(TEST_REPORTING);
            if (s_shmoo.phase == SHMOO_EXECUTING) {
                set_shmoo_result((1U << PC_FUNCTIONAL_DIE_COUNT) - 1U);
                return poll_shmoo(sink);
            }
            if (s_test.type != TEST_SHMOO) {
                s_test.delivery.result.elapsed_ms =
                    s_test.type == TEST_PARA ? (uint32_t)(app_now_ms() - s_test.accepted_ms) : 0U;
                s_test.delivery_pending = DELIVERY_TRAINING_FAILED;
                return 0;
            }
        }
        if (error) return preparation_failed(error, sink);
        /* 本点SPL已就绪，扫频点必须有本次DDRbin请求及成功入队的回答。 */
        if (s_shmoo.phase == SHMOO_EXECUTING && s_test.timing.frequency >= 0 &&
            (!s_test.check_frequency_tx || rk_link_frequency_status(s_test.cookie) == 0))
            return preparation_failed(BUSINESS_NOT_SUPPORTED, sink);
        transition(TEST_CONFIGURING);
        if (s_test.ready_required) s_test.startup_since_ms = app_now_ms();
    }
    if (s_test.timing_inflight) {
        rk_response_t event;
        do { if (!rk_link_receive(&event)) return 0; } while (event.cookie != s_test.cookie);
        s_test.timing_inflight = 0U;
        if (event.status != RK_RESPONSE_SENT)
            return preparation_failed(event.status == RK_RESPONSE_TX_FAILED   ? BUSINESS_TX_FAILED
                                      : event.status == RK_RESPONSE_POWER_OFF ? BUSINESS_POWER_OFF
                                                                              : BUSINESS_EXECUTION_FAILED,
                                      sink);
        if ((s_test.timing.present >> s_test.timing_cursor) == 0U)
            rk_timing_readback_settings_done();
    }
    /* 丢弃后收完已入队设置，不继续投递；SLT仍保留原有占用，不自动取消其执行。 */
    if (!s_test.owner_connected || s_test.discarded) {
        rk_timing_readback_settings_done();
        if (s_test.check_frequency_tx) pc_power_service_invalidate();
        rk_link_frequency_end(s_test.cookie);
        transition(s_test.type == TEST_SLT ? TEST_RUNNING : TEST_IDLE);
        if (s_test.type == TEST_SLT) s_test.slt_cancelled = handoff_slt_cancel(s_test.cookie) != 0;
        return 0;
    }
    /* 准备结束后掉电不能继续发送，也不能把最后一个SENT当成仍已准备好的SLT。 */
    if (pwr_ctrl_get_state() != PWR_CTRL_STATE_ON) return preparation_failed(BUSINESS_POWER_OFF, sink);
    if (s_test.type == TEST_SLT && s_test.timing.present &&
        handoff_slt_status(s_test.cookie) == HANDOFF_SLT_EARLY_EDK) {
        return preparation_failed(BUSINESS_NOT_READY, sink);
    }
    if (s_test.check_frequency_tx && rk_link_frequency_status(s_test.cookie) < 0)
        return preparation_failed(BUSINESS_TX_FAILED, sink);
    if (s_test.ready_required) {
        int ready = rk_link_ready_poll(s_test.cookie);
        if (ready < 0) return preparation_failed(BUSINESS_NOT_READY, sink);
        if (!ready) {
            if ((uint32_t)(app_now_ms() - s_test.startup_since_ms) >= PC_CONFIG_STARTUP_TIMEOUT_MS)
                return preparation_failed(BUSINESS_TIMEOUT, sink);
            return 0;
        }
        s_test.ready_required = 0U;
    }
    /* 无普通时序的SLT在等待010D时仍可收到0x35，此期间继续检查回复发送状态。 */
    if (s_test.type != TEST_SLT || s_test.timing.present) {
        s_test.check_frequency_tx = 0U;
        rk_link_frequency_end(s_test.cookie);
    }
    unsigned next = s_test.timing_cursor;
    while (next < PC_TIMING_PARAMETER_COUNT && !(s_test.timing.present & (1U << next))) ++next;
    if (next < PC_TIMING_PARAMETER_COUNT) {
        error = queue_timing(&s_test.timing, &s_test.timing_cursor, s_test.cookie);
        if (error) return preparation_failed(error, sink);
        s_test.timing_inflight = 1U;
        return 0;
    }
    /* 回读结束后再开启FUNC采样窗口或允许SLT进入后级。 */
    if (rk_timing_readback_busy()) return 0;
    /* 首项须等完整010D入TCP队列；离线期间可以先准备电源、频率和普通时序。 */
    if (s_shmoo.phase != SHMOO_EXECUTING && s_chip_info_state != CHIP_INFO_SENT) return 0;
    s_test.check_frequency_tx = 0U;
    int report = s_test.type == TEST_SLT || s_test.report_prepared;
    int result = 0;
    if (report && sink) {
        result = s_test.type == TEST_SLT ? slt_status_response(TEST_COMPLETED, BUSINESS_OK, sink)
                                         : command_status_response(current_channel()->start_command, s_test.index,
                                                                   TEST_COMPLETED, BUSINESS_OK, sink);
        if (result != TEST_OUTPUT_READY) {
            if (s_test.type != TEST_SLT) {
                s_test.owner_connected = 0U;
                transition(TEST_IDLE);
            }
            return result;
        }
    }
    if (s_test.type != TEST_SLT && (error = queue_test(&s_test.pending, s_test.type != TEST_SHMOO)) != BUSINESS_OK)
        return preparation_failed(error, sink);
    if (s_test.type == TEST_SLT && !handoff_slt_prepared(s_test.cookie)) {
        return preparation_failed(BUSINESS_NOT_READY, sink);
    }
    if (report && !sink) {
        s_test.offline_prepare_pending = true;
        s_test.offline_prepare_error = BUSINESS_OK;
    }
    transition(TEST_RUNNING);
    return result;
}

/* 组包完成或原连接明确放弃后才释放；TIMEOUT仍须等待RK恢复事件。 */
static void release_delivery(void)
{
    if (s_test.delivery_pending != DELIVERY_RK || s_test.delivery.status != RK_RESPONSE_TIMEOUT) {
        transition(TEST_IDLE);
        s_test.owner_connected = 0U;
    } else transition(TEST_WAIT_RECOVERY);
    s_test.delivery_pending = DELIVERY_NONE;
}

static business_error_t begin_stop(stop_owner_t owner)
{
    if (s_test.phase == TEST_STOPPING && (!s_stop.error || !s_stop.reported)) {
        if (owner == STOP_FOR_TEST) return BUSINESS_BUSY;
        s_stop.replies |= owner;
        return BUSINESS_OK;
    }
    business_error_t error = pc_power_service_stop();
    if (error && owner != STOP_FOR_SITE) return error;
    monitor_voltage_cal_freeze(1);
    pc_result_cancel();
    s_test.offline_prepare_pending = false;
    discard_shmoo();
    if (s_test.phase == TEST_RUNNING && s_test.type == TEST_CONSOLE) finish_console_func("stopped");
    else if (s_test.phase != TEST_IDLE && !s_test.discarded)
        pc_trace_discard(s_test.cookie, owner == STOP_FOR_ROUND ? "0107" : "stop");
    s_test.discarded = 1U;
    s_test.owner_connected = 0U;
    s_test.timing_inflight = 0U;
    s_test.delivery_pending = DELIVERY_NONE;
    if (s_test.phase == TEST_IDLE) s_test.type = TEST_NONE;
    transition(TEST_STOPPING); /* 直到RK任务确认清理完毕，下一算法仍须返回busy。 */
    rk_link_frequency_end(s_test.cookie);
    monitor_idd_cancel();
    handoff_mcu_stop();
    rk_task_stop_begin();
    s_stop.replies = owner;
    s_stop.power_done = s_stop.reported = 0U;
    s_stop.error = error;
    return BUSINESS_OK;
}

business_error_t pc_test_service_stop(void)
{
    return begin_stop(STOP_FOR_TEST);
}

business_error_t pc_test_service_stop_console(void)
{
    return begin_stop(STOP_FOR_CONSOLE);
}

void pc_test_service_stop_site(void)
{
    s_round_active = 0U;
    rk_ddr_capacity_round_end(false);
    (void)begin_stop(STOP_FOR_SITE);
}

static int poll_stop(const test_sink_t *sink)
{
    if (!s_stop.power_done && !s_stop.error &&
        pc_power_service_take(PC_POWER_OFF, &s_stop.error)) {
        s_stop.power_done = s_stop.error == BUSINESS_OK;
        s_stop.cleanup_since_ms = app_now_ms();
    }
    int ready = s_stop.power_done && pwr_ctrl_get_state() == PWR_CTRL_STATE_OFF &&
                !handoff_mcu_busy() && rk_task_stop_ready();
    if (!ready && s_stop.power_done && !s_stop.error &&
        (uint32_t)(app_now_ms() - s_stop.cleanup_since_ms) >= PC_STOP_CLEANUP_TIMEOUT_MS)
        s_stop.error = BUSINESS_TIMEOUT;
    if (!s_stop.error && !ready) return 0;
    if (s_stop.reported) return 0;
    int result = TEST_NO_OUTPUT;
    const uint8_t pc_replies = STOP_FOR_TEST | STOP_FOR_ROUND;
    if (s_stop.replies & pc_replies) {
        if (!sink) return 0;
        stop_owner_t owner = (s_stop.replies & STOP_FOR_TEST) ? STOP_FOR_TEST : STOP_FOR_ROUND;
        uint16_t command = owner == STOP_FOR_TEST ? PC_COMMAND_STOP_TEST : PC_COMMAND_ROUND_END;
        result = command_reply(command, s_stop.error ? TEST_FAILED : TEST_COMPLETED, s_stop.error, NULL, sink);
        if (result != TEST_OUTPUT_READY) return 0;
        s_stop.replies &= (uint8_t)~owner;
        if (s_stop.replies & pc_replies) return result;
    }
    s_stop.reported = 1U;
    if (!s_stop.error) {
        rk_task_stop_end();
        transition(TEST_IDLE);
        s_last_frequency = -1;
    }
    pc_site_stop_finished(s_stop.error);
    if (s_stop.replies & STOP_FOR_CONSOLE) log_console_complete_force_off(business_error_name(s_stop.error));
    return result;
}

/* 通信或执行错误不能记成DDR失败，PC协议与调试命令使用相同的错误名。 */
static business_error_t rk_result_error(rk_response_status_t status)
{
    switch (status) {
    case RK_RESPONSE_TIMEOUT:
        return BUSINESS_TIMEOUT;
    case RK_RESPONSE_TX_FAILED:
        return BUSINESS_TX_FAILED;
    case RK_RESPONSE_INVALID:
        return BUSINESS_INVALID_ARGUMENT;
    case RK_RESPONSE_POWER_OFF:
        return BUSINESS_POWER_OFF;
    default:
        return BUSINESS_EXECUTION_FAILED;
    }
}

int test_poll(const test_sink_t *sink)
{
    /* 空闲和普通冷启动准备可积累样本。停机、断线待回收和 Shmoo 各点沿用原档。 */
    if (s_test.phase != TEST_STOPPING && s_shmoo.phase == SHMOO_IDLE &&
        (s_test.phase == TEST_IDLE || (s_test.phase == TEST_PREPARING && s_test.type != TEST_SLT && !s_test.discarded)))
        monitor_voltage_cal_freeze(0);
    /* 即使有连接且response=NULL也须推进停止；最终应答仍只由next_response领取。 */
    if (s_test.phase == TEST_STOPPING) return poll_stop(sink);
    /* OFF停留和Boot设置已完成，下一阶段才真正上电；此时绑定0x35，排除旧启动的迟到查询。 */
    if (s_shmoo.phase == SHMOO_EXECUTING && s_test.phase == TEST_PREPARING && !s_test.check_frequency_tx &&
        s_test.timing.frequency >= 0 && pc_power_service_diagnostic()->phase == PC_POWER_BOOT_SETTLE) {
        rk_link_frequency_begin(s_test.cookie, s_test.timing.frequency);
        s_test.check_frequency_tx = 1U;
    }
    if (sink) s_round_offline = false;
    if (poll_chip_info(sink)) return TEST_OUTPUT_READY;
    if (s_test.owner_connected && !sink && (!s_round_offline || !s_round_active || s_test.type == TEST_SLT)) return 0;
    if (s_test.offline_prepare_pending && sink) {
        business_error_t error = s_test.offline_prepare_error;
        int ready = command_status_response(current_channel()->start_command, s_test.index,
                                            error ? TEST_FAILED : TEST_COMPLETED, error, sink);
        if (ready == TEST_OUTPUT_READY) {
            if (error) {
                transition(TEST_IDLE);
                s_test.owner_connected = 0U;
            }
            s_test.offline_prepare_pending = false;
        }
        return ready;
    }
    if (s_shmoo.phase != SHMOO_IDLE && s_shmoo.phase != SHMOO_EXECUTING) return poll_shmoo(sink);
    if (s_test.phase == TEST_PREPARING || s_test.phase == TEST_CONFIGURING) {
        int ready = poll_preparation(sink);
        if (s_test.delivery_pending != DELIVERY_TRAINING_FAILED) return ready;
    }
    if (s_test.phase != TEST_IDLE && s_test.type == TEST_SLT) return poll_slt_completion(sink);
    rk_response_t result;
    for (;;) {
        if (s_test.delivery_pending == DELIVERY_NONE) {
            if (!rk_link_receive(&result)) return 0;
            if (s_test.phase == TEST_IDLE || result.cookie != s_test.cookie) continue;
            if (s_test.phase == TEST_WAIT_RECOVERY && result.status != RK_RESPONSE_RECOVERED) continue;
            if (result.status == RK_RESPONSE_RECOVERED) {
                transition(TEST_IDLE);
                s_test.owner_connected = 0U;
                continue; /* 迟到结果只解除未知状态，不补报第二个“测试成功”。 */
            }
            if (s_test.type == TEST_CONSOLE) {
                char summary[96];
                if (result.status == RK_RESPONSE_COMPLETE) {
                    pc_trace_format_result(&result.result, summary, sizeof(summary));
                    finish_console_func(summary);
                } else {
                    finish_console_func(business_error_name(rk_result_error(result.status)));
                }
                s_test.delivery = result;
                s_test.delivery_pending = DELIVERY_RK;
                release_delivery();
                continue;
            }
            /* 统计在首次领取时冻结；不是RK或JEDEC定义的同步IDD测量窗口。 */
            if (s_test.type != TEST_PARA && s_test.type != TEST_SHMOO) {
                if (!s_test.discarded && result.status == RK_RESPONSE_COMPLETE) monitor_idd_finish();
                else monitor_idd_cancel();
            }
            if (result.status == RK_RESPONSE_COMPLETE) {
                if (s_test.type == TEST_PARA) result.result.elapsed_ms = (uint32_t)(app_now_ms() - s_test.accepted_ms);
                pc_trace_result(s_test.name, s_test.index, &result.result);
            }
            s_test.delivery = result;
            transition(TEST_REPORTING);
            s_test.delivery_pending = DELIVERY_RK;
        }
        result = s_test.delivery;
        if (s_shmoo.phase == SHMOO_EXECUTING && result.status == RK_RESPONSE_COMPLETE) {
            uint8_t failed = 0U;
            for (unsigned i = 0U; i < result.result.failure_count; ++i)
                failed |= (uint8_t)(1U << result.result.failures[i].die);
            s_test.delivery_pending = DELIVERY_NONE;
            set_shmoo_result(failed);
            return poll_shmoo(sink);
        }
        if (!s_test.owner_connected || s_test.discarded) {
            if (s_shmoo.phase == SHMOO_EXECUTING) discard_shmoo();
            release_delivery();
            continue;
        }
        if (s_test.delivery_pending == DELIVERY_RK && result.status == RK_RESPONSE_COMPLETE &&
            s_test.type == TEST_FUNC && !s_test.measurement_frozen) {
            if (!monitor_func_result_get(&s_test.delivery.measurement)) return 0;
            s_test.measurement_frozen = true;
        }
        if (!sink) return 0; /* 已冻结测量值与耗时，重连后用新连接的序号组包。 */
        int ready;
        if (s_test.delivery_pending == DELIVERY_TRAINING_FAILED) {
            test_algorithm_result_t report = {.category = current_channel()->algorithm_type,
                                              .name = s_test.name,
                                              .index = s_test.index,
                                              .site_id = s_test.site_id,
                                              .elapsed_ms = result.result.elapsed_ms,
                                              .training_failed = true};
            ready = sink->algorithm(sink->context, current_channel()->result_command, &report);
        } else if (result.status == RK_RESPONSE_COMPLETE) {
            pc_functional_die_result_t dies[PC_FUNCTIONAL_DIE_COUNT] = {{0U, "", 0U}, {0U, "", 0U}};
            _Static_assert(PC_FUNCTIONAL_DIE_COUNT == RK_RESULT_DIE_COUNT, "RK and PC die counts must agree");
            for (uint8_t i = 0; i < result.result.failure_count; ++i) {
                const rk_failure_detail_t *failure = &result.result.failures[i];
                dies[failure->die].failed = 1;
                dies[failure->die].error_address = failure->error_address;
            }
            test_algorithm_result_t report = {.category = current_channel()->algorithm_type,
                                              .name = s_test.name,
                                              .index = s_test.index,
                                              .site_id = s_test.site_id,
                                              .elapsed_ms = result.result.elapsed_ms,
                                              .dies = dies,
                                              .measurement = &s_test.delivery.measurement};
            ready = sink->algorithm(sink->context, current_channel()->result_command, &report);
        } else {
            ready =
                status_response(current_channel()->start_command, s_test.index, rk_result_error(result.status), sink);
            if (ready == TEST_OUTPUT_READY && s_shmoo.phase == SHMOO_EXECUTING) s_shmoo.phase = SHMOO_IDLE;
        }
        if (ready != TEST_OUTPUT_READY) return 0;
        /* 业务结果交给分发层，后者保存0105/0109直到TCP确认。 */
        release_delivery();
        return ready;
    }
}

void pc_test_service_disconnected(void)
{
    s_stop.replies &= STOP_FOR_CONSOLE; /* 8888断线只取消PC应答；调试口仍等下电终态。 */
    if (s_test.phase == TEST_RUNNING && s_test.type == TEST_CONSOLE) return;
    if (s_round_active && s_test.phase != TEST_STOPPING && !(s_test.phase != TEST_IDLE && s_test.type == TEST_SLT)) {
        s_round_offline = true;
        /* 已组包但尚未完整入队的010D须用新连接重新组包；容量快照已冻结。 */
        if (s_chip_info_state == CHIP_INFO_SENDING) s_chip_info_state = CHIP_INFO_WAIT_LOG;
        return;
    }
    s_round_offline = false;
    if (s_test.phase != TEST_IDLE && !s_test.discarded && s_test.type != TEST_SLT)
        pc_trace_discard(s_test.cookie, "disconnect");
    if (!slt_keeps_boot_frequency()) rk_link_frequency_end(s_test.cookie);
    if (s_round_active) {
        /* 未提交0107的轮次随连接结束，清除高温闪烁；已提交的结果继续显示。 */
        test_board_clear_lights();
        s_round_active = 0U;
    }
    rk_ddr_capacity_round_end(false);
    /* 末点算法已投递或正在下电时继续收尾；原连接离开后只回收事件。 */
    if (s_shmoo.phase != SHMOO_WAIT_OFF && !(s_shmoo.phase == SHMOO_EXECUTING && s_test.phase != TEST_PREPARING &&
                                             s_test.phase != TEST_CONFIGURING && pc_shmoo_is_last(&s_shmoo.plan)))
        discard_shmoo();
    s_test.discarded = 1U;
    s_test.owner_connected = 0U;
}
