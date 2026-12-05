#include "test_stop.h"
#include "test_round.h"
#include "app_clock.h"
#include "handoff_mcu.h"
#include "log_console.h"
#include "pc_command.h"
#include "pc_power_service.h"
#include "pwr_ctrl_state.h"
#include "pc_result_delivery.h"
#include "pc_site_control.h"
#include "rk_task_control.h"

typedef enum { STOP_FOR_SITE = 0, STOP_FOR_TEST = 1, STOP_FOR_ROUND = 2, STOP_FOR_CONSOLE = 4 } stop_owner_t;
static struct {
    uint8_t replies, power_done, reported;
    uint32_t cleanup_since_ms;
    business_error_t error;
} s_stop;
#define PC_STOP_CLEANUP_TIMEOUT_MS 3000U
static business_error_t begin_stop(stop_owner_t owner)
{
    if (test_execution_phase() == TEST_STOPPING && (!s_stop.error || !s_stop.reported)) {
        if (owner == STOP_FOR_TEST) return BUSINESS_BUSY;
        s_stop.replies |= owner;
        return BUSINESS_OK;
    }
    business_error_t error = pc_power_service_stop();
    if (error && owner != STOP_FOR_SITE) return error;
    test_execution_cancel(owner == STOP_FOR_ROUND);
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
    test_round_close(false);
    (void)begin_stop(STOP_FOR_SITE);
}

int test_stop_poll(const test_sink_t *sink)
{
    if (!s_stop.power_done && !s_stop.error && pc_power_service_take(PC_POWER_OFF, &s_stop.error)) {
        s_stop.power_done = s_stop.error == BUSINESS_OK;
        s_stop.cleanup_since_ms = app_now_ms();
    }
    int ready =
        s_stop.power_done && pwr_ctrl_get_state() == PWR_CTRL_STATE_OFF && !handoff_mcu_busy() && rk_task_stop_ready();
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
        result = test_sink_command(command, s_stop.error ? TEST_FAILED : TEST_COMPLETED, s_stop.error, NULL, sink);
        if (result != TEST_OUTPUT_READY) return 0;
        s_stop.replies &= (uint8_t)~owner;
        if (s_stop.replies & pc_replies) return result;
    }
    s_stop.reported = 1U;
    if (!s_stop.error) {
        rk_task_stop_end();
        test_execution_stopped();
    }
    pc_site_stop_finished(s_stop.error);
    if (s_stop.replies & STOP_FOR_CONSOLE) log_console_complete_force_off(business_error_name(s_stop.error));
    return result;
}

business_error_t test_execution_stop_round(bool *pending)
{
    *pending = pc_test_service_busy() || pc_power_service_busy() || handoff_mcu_busy() ||
               pwr_ctrl_get_state() != PWR_CTRL_STATE_OFF;
    if (*pending) return begin_stop(STOP_FOR_ROUND);
    pc_result_cancel();
    return BUSINESS_OK;
}

bool test_stop_failed(void)
{
    return s_stop.error != BUSINESS_OK;
}

void test_stop_disconnected(void)
{
    s_stop.replies &= STOP_FOR_CONSOLE;
}
