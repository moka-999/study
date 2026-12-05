#include "test_round.h"
#include "test_stop.h"
#include "b2_protocol.h"
#include "app_clock.h"
#include "handoff_mcu.h"
#include "pc_command.h"
#include "pc_power_service.h"
#include "test_board.h"

static enum { ROUND_IDLE, ROUND_CONNECTED, ROUND_SUSPENDED } s_round;
static enum {
    CHIP_INFO_WAIT_BOOT,
    CHIP_INFO_WAIT_POWER_ON,
    CHIP_INFO_WAIT_LOG,
    CHIP_INFO_SENDING,
    CHIP_INFO_SENT
} s_chip_info_state;
static uint32_t s_chip_info_start_ms;

bool test_round_active(void)
{
    return s_round != ROUND_IDLE;
}

bool test_round_offline(void)
{
    return s_round == ROUND_SUSPENDED;
}

void test_round_resume(void)
{
    if (test_round_offline()) s_round = ROUND_CONNECTED;
}

void test_round_suspend(void)
{
    if (!test_round_active()) return;
    s_round = ROUND_SUSPENDED;
    /* A partially transmitted 010D must be encoded again for the next connection. */
    if (s_chip_info_state == CHIP_INFO_SENDING) s_chip_info_state = CHIP_INFO_WAIT_LOG;
}

void test_round_close(bool completed)
{
    s_round = ROUND_IDLE;
    rk_ddr_capacity_round_end(completed);
}

bool test_round_chips_sent(void)
{
    return s_chip_info_state == CHIP_INFO_SENT;
}

/* 0106 本身不上电。复用已启动的 RK 时，从首项受理起等日志；冷启动另等本次上电。 */
void test_round_select_boot(bool cold_boot, uint32_t accepted_ms)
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

int test_round_poll_chips(const test_sink_t *sink)
{
    if (!test_round_active() || s_chip_info_state >= CHIP_INFO_SENDING) return 0;
    if (s_chip_info_state == CHIP_INFO_WAIT_POWER_ON) {
        const pc_power_diagnostic_t *power = pc_power_service_diagnostic();
        /* 电源每推进一步就会轮询本服务，包括 sink 为空的后台轮询。 */
        if (power->phase == PC_POWER_WAIT_ON) s_chip_info_start_ms = power->phase_since_ms;
        else if (test_execution_phase() == TEST_PREPARING && !power->error) return 0;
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
    if (test_round_active() && s_chip_info_state == CHIP_INFO_SENDING) s_chip_info_state = CHIP_INFO_SENT;
}

int pc_test_round_update_modes(uint8_t mask, const uint8_t modes[3])
{
    return test_board_update_modes(test_round_active(), mask, modes);
}

test_output_t test_round_begin(const test_sink_t *sink)
{
    business_error_t error = BUSINESS_OK;
    if (test_round_active() || pc_test_service_busy() || pc_power_service_busy() || handoff_mcu_busy())
        error = BUSINESS_BUSY;
    int result = test_sink_command(PC_COMMAND_ROUND_BEGIN, error ? TEST_FAILED : TEST_COMPLETED, error, NULL, sink);
    if (error || result != TEST_OUTPUT_READY) return result;
    if (!test_board_round_lights(0U, 1))
        return test_sink_command(PC_COMMAND_ROUND_BEGIN, TEST_FAILED, BUSINESS_EXECUTION_FAILED, NULL, sink);
    s_round = ROUND_CONNECTED;
    s_chip_info_state = CHIP_INFO_WAIT_BOOT;
    rk_ddr_capacity_round_begin();
    return result;
}

test_output_t test_round_end(uint32_t failed_mask, const test_sink_t *sink)
{
    business_error_t error = BUSINESS_OK;
    if (failed_mask >> B2_MIRROR_COUNT) error = BUSINESS_INVALID_ARGUMENT;
    else if (!test_round_active()) error = BUSINESS_INVALID_STATE;
    int result = test_sink_command(PC_COMMAND_ROUND_END, error ? TEST_FAILED : TEST_COMPLETED, error, NULL, sink);
    if (error || result != TEST_OUTPUT_READY) return result;
    if (!test_board_round_lights(failed_mask, 0))
        return test_sink_command(PC_COMMAND_ROUND_END, TEST_FAILED, BUSINESS_EXECUTION_FAILED, NULL, sink);
    /* 已掉电且业务空闲时可直接完成；其余情况把启动、算法或SLT交给同一停机流程。 */
    bool stopping;
    error = test_execution_stop_round(&stopping);
    if (error) {
        (void)test_board_round_lights(0U, 1);
        return test_sink_command(PC_COMMAND_ROUND_END, TEST_FAILED, error, NULL, sink);
    }
    test_round_close(true);
    return stopping ? TEST_NO_OUTPUT : result;
}
