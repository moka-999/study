#include "pc_power_service.h"
#include "power_board.h"
#include "app_clock.h"
#include <string.h>

static pc_power_config_t s_config;
static pc_power_rk_adapter_t s_rk;
static pc_power_diagnostic_t s_diag;
static pc_power_target_t s_target, s_ready_target;
static uint8_t s_configured, s_ready_valid;
static pc_power_action_t s_ready_action; /* 成功配置用途；SLT完成不等价于RK算法就绪。 */

static int prepares_test(pc_power_action_t action)
{
    return action == PC_POWER_PREPARE_TEST || action == PC_POWER_PREPARE_SLT;
}

static int needs_rk_ready(void)
{
    return s_diag.action == PC_POWER_RESTART || s_diag.action == PC_POWER_PREPARE_TEST;
}

static void remember_target(void)
{
    s_ready_target = s_target;
    s_ready_action = s_diag.action;
    s_ready_valid = 1U;
}

int pc_power_service_configure(const pc_power_config_t *config,
                               const pc_power_rk_adapter_t *adapter)
{
    if (pc_power_service_busy() || pwr_ctrl_get_state() != PWR_CTRL_STATE_OFF) return -1;
    if (config) {
        const uint32_t timeouts[] = {config->transition_timeout_ms, config->ready_timeout_ms};
        for (unsigned i = 0; i < sizeof(timeouts) / sizeof(timeouts[0]); ++i)
            if (!timeouts[i] || timeouts[i] > INT32_MAX) return -1;
        if (config->off_hold_ms > INT32_MAX || config->boot_settle_ms > INT32_MAX) return -1;
        s_config = *config;
    }
    s_configured = config != NULL;
    s_rk = adapter ? *adapter : (pc_power_rk_adapter_t){0};
    s_ready_valid = 0U;
    return 0;
}

int pc_power_service_busy(void) { return s_diag.phase != PC_POWER_IDLE; }
void pc_power_service_invalidate(void) { s_ready_valid = 0U; }
const pc_power_diagnostic_t *pc_power_service_diagnostic(void) { return &s_diag; }

static void enter(pc_power_phase_t phase)
{
    s_diag.phase = phase;
    /* 在同步DAC/总线操作之后重新取时，不能把I/O耗时算成输出稳定等待。 */
    s_diag.phase_since_ms = app_now_ms();
    power_board_phase_changed(&s_diag);
}

static void complete(business_error_t error)
{
    s_diag.error = error;
    if (error) {
        s_diag.failed_phase = s_diag.phase;
        s_ready_valid = 0U;
    }
    enter(PC_POWER_DONE);
}

static int elapsed(uint32_t duration)
{
    return (uint32_t)(app_now_ms() - s_diag.phase_since_ms) >= duration;
}

static int same_target(const pc_power_target_t *a, const pc_power_target_t *b)
{
    return a->memory_type == b->memory_type && a->boot_mode == b->boot_mode &&
           memcmp(a->mv, b->mv, sizeof(a->mv)) == 0;
}

static business_error_t power_error(pwr_ctrl_result_t result)
{
    if (result == PWR_CTRL_OK) return BUSINESS_OK;
    if (result == PWR_CTRL_ERR_NOT_CONFIGURED) return BUSINESS_NOT_CONFIGURED;
    if (result == PWR_CTRL_ERR_BUSY || result == PWR_CTRL_ERR_RESOURCE_BUSY) return BUSINESS_BUSY;
    if (result == PWR_CTRL_ERR_PARAM) return BUSINESS_INVALID_ARGUMENT;
    return BUSINESS_EXECUTION_FAILED;
}

static int arm_rk(void)
{
    /* 每次启动用新令牌；旧心跳不能确认下一轮启动。 */
    if (++s_diag.rk_token == 0U) ++s_diag.rk_token;
    return s_rk.begin(s_diag.rk_token) == 0;
}

business_error_t pc_power_service_start(pc_power_action_t action, const pc_power_target_t *target, uint8_t reboot)
{
    if ((unsigned)action > PC_POWER_PREPARE_SLT || reboot > 1U || (prepares_test(action) != (target != NULL)))
        return BUSINESS_INVALID_ARGUMENT;
    if (pc_power_service_busy()) return BUSINESS_BUSY;
    if (!s_configured) return BUSINESS_NOT_CONFIGURED;
    pwr_ctrl_state_t state = pwr_ctrl_get_state();
    if (state == PWR_CTRL_STATE_FAULT) return BUSINESS_EXECUTION_FAILED;
    if (state != PWR_CTRL_STATE_OFF && state != PWR_CTRL_STATE_ON) return BUSINESS_BUSY;
    if (action == PC_POWER_RESTART && state != PWR_CTRL_STATE_ON) return BUSINESS_INVALID_STATE;

    pc_power_target_t next = {0};
    if (target) next = *target;
    else power_board_training_target(&next);
    if (action != PC_POWER_OFF) {
        if ((unsigned)next.memory_type > DDR_MEMORY_LPDDR4X || !ddr_voltage_targets_valid(next.mv) ||
            (target && (unsigned)target->boot_mode >= BOOT_MODE_COUNT))
            return BUSINESS_INVALID_ARGUMENT;
        if (!pwr_ctrl_is_configured()) return BUSINESS_NOT_CONFIGURED;
    }
    /* SLT须重新走服务器下载启动流程；FUNC/PARA可以复用相同的成功配置。 */
    int reuse = action == PC_POWER_PREPARE_TEST && target && !reboot &&
                state == PWR_CTRL_STATE_ON && s_ready_valid &&
                s_ready_action == action &&
                same_target(target, &s_ready_target);
    if (!reuse && (action == PC_POWER_RESTART || action == PC_POWER_PREPARE_TEST) && (!s_rk.begin || !s_rk.poll))
        return BUSINESS_NOT_READY;

    s_diag.action = action;
    s_diag.error = BUSINESS_OK;
    s_diag.failed_phase = PC_POWER_IDLE;
    s_target = next;
    if (reuse || (action == PC_POWER_ON && state == PWR_CTRL_STATE_ON) ||
        (action == PC_POWER_OFF && state == PWR_CTRL_STATE_OFF)) {
        complete(BUSINESS_OK);
        return BUSINESS_OK;
    }
    s_ready_valid = 0U;
    if (state == PWR_CTRL_STATE_ON) enter(PC_POWER_REQUEST_OFF);
    else enter(PC_POWER_OFF_HOLD);
    return BUSINESS_OK;
}

business_error_t pc_power_service_stop(void)
{
    if (!s_configured) return BUSINESS_NOT_CONFIGURED;
    s_ready_valid = 0U;
    s_diag.action = PC_POWER_OFF;
    s_diag.error = BUSINESS_OK;
    s_diag.failed_phase = PC_POWER_IDLE;
    pwr_ctrl_state_t state = pwr_ctrl_get_state();
    if (state == PWR_CTRL_STATE_OFF) complete(BUSINESS_OK);
    /* 已经反序下电时只等待，不能重复请求而缩短既有轨间延时。 */
    else if (state == PWR_CTRL_STATE_WAIT_SECOND_RAIL_OFF) enter(PC_POWER_WAIT_OFF);
    else enter(PC_POWER_REQUEST_OFF);
    return BUSINESS_OK;
}

static void request_off(void)
{
    /* 已确认采用直接切电：不发送关机TLV、不等待RK应答；仍走事务锁和轨间时序。 */
    business_error_t error = power_error(power_board_off());
    if (error) complete(error);
    else enter(PC_POWER_WAIT_OFF);
}

static void wait_off(void)
{
    pwr_ctrl_state_t state = pwr_ctrl_get_state();
    if (state == PWR_CTRL_STATE_FAULT) complete(BUSINESS_EXECUTION_FAILED);
    else if (state == PWR_CTRL_STATE_OFF) {
        if (s_diag.failed_phase == PC_POWER_WAIT_RK_READY) {
            /* 冷启动训练已超时，到达OFF才交付原测试失败；不再用该点配置上电。 */
            enter(PC_POWER_DONE);
        } else if (s_diag.action == PC_POWER_OFF) complete(BUSINESS_OK);
        else enter(PC_POWER_OFF_HOLD);
    } else if (elapsed(s_config.transition_timeout_ms)) complete(BUSINESS_TIMEOUT);
}

static void off_hold(void)
{
    if (pwr_ctrl_get_state() != PWR_CTRL_STATE_OFF) {
        complete(BUSINESS_INVALID_STATE);
        return;
    }
    if (!elapsed(s_config.off_hold_ms)) return;
    if (prepares_test(s_diag.action)) {
        pwr_ctrl_result_t result = power_board_set_boot(s_target.boot_mode);
        if (result != PWR_CTRL_OK) {
            complete(power_error(result));
            return;
        }
    }
    enter(PC_POWER_BOOT_SETTLE);
}

static void boot_settle(void)
{
    if (pwr_ctrl_get_state() != PWR_CTRL_STATE_OFF) {
        complete(BUSINESS_INVALID_STATE);
        return;
    }
    if (!elapsed(s_config.boot_settle_ms)) return;
    if (needs_rk_ready() && !arm_rk()) {
        complete(BUSINESS_NOT_READY);
        return;
    }
    business_error_t error = power_error(power_board_training_on(&s_target));
    if (error) complete(error);
    else enter(PC_POWER_WAIT_ON);
}

static void wait_on(void)
{
    pwr_ctrl_state_t state = pwr_ctrl_get_state();
    if (state == PWR_CTRL_STATE_FAULT) complete(BUSINESS_EXECUTION_FAILED);
    else if (state == PWR_CTRL_STATE_ON) {
        if (needs_rk_ready()) enter(PC_POWER_WAIT_RK_READY);
        else {
            if (s_diag.action == PC_POWER_PREPARE_SLT) remember_target();
            complete(BUSINESS_OK);
        }
    } else if (state == PWR_CTRL_STATE_OFF) complete(BUSINESS_POWER_OFF);
    else if (elapsed(s_config.transition_timeout_ms)) complete(BUSINESS_TIMEOUT);
}

static void wait_ready(void)
{
    if (pwr_ctrl_get_state() != PWR_CTRL_STATE_ON) {
        complete(BUSINESS_POWER_OFF);
        return;
    }
    if (elapsed(s_config.ready_timeout_ms)) {
        if (s_diag.action == PC_POWER_PREPARE_TEST) {
            s_diag.failed_phase = PC_POWER_WAIT_RK_READY;
            s_diag.error = BUSINESS_TIMEOUT;
            enter(PC_POWER_REQUEST_OFF);
        } else complete(BUSINESS_TIMEOUT);
        return;
    }
    int result = s_rk.poll(s_diag.rk_token);
    if (result == 1) {
        if (s_diag.action == PC_POWER_PREPARE_TEST) {
            remember_target();
        }
        complete(BUSINESS_OK);
    } else if (result < 0) complete(BUSINESS_NOT_READY);
}

void pc_power_service_poll(void)
{
    /* 轨内毫秒时序仍由defaultTask推进；此表只推进直接关电/Boot/心跳就绪。 */
    static void (*const handlers[])(void) = {
        [PC_POWER_IDLE] = NULL, [PC_POWER_REQUEST_OFF] = request_off,
        [PC_POWER_WAIT_OFF] = wait_off, [PC_POWER_OFF_HOLD] = off_hold,
        [PC_POWER_BOOT_SETTLE] = boot_settle, [PC_POWER_WAIT_ON] = wait_on,
        [PC_POWER_WAIT_RK_READY] = wait_ready, [PC_POWER_DONE] = NULL
    };
    if (s_ready_valid && pwr_ctrl_get_state() != PWR_CTRL_STATE_ON) s_ready_valid = 0U;
    if (handlers[s_diag.phase]) handlers[s_diag.phase]();
}

int pc_power_service_take(pc_power_action_t action, business_error_t *error)
{
    if (!error || s_diag.phase != PC_POWER_DONE || s_diag.action != action) return 0;
    *error = s_diag.error;
    s_diag.phase = PC_POWER_IDLE;
    return 1;
}
