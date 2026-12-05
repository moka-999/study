#include "console_test_commands.h"
#include "hal_if.h"
#include "log_console.h"
#include "pc_test_message.h"
#include "test_execution.h"
#include "pc_site_control.h"
#include "pc_power_reply.h"
#include "rk_task_control.h"
#include "handoff_mcu.h"
#ifdef B1_MAINTENANCE
#include "b1_maintenance.h"
#endif
#include <stdio.h>
#include <string.h>

#if defined(B1_RK_UART)
static log_console_power_request_t s_console_power;
static int64_t s_next_manual_frequency = -1; /* 控制台暂存，只有受理start rk才消费。 */

static const char *debug_set(const char *name, int64_t value)
{
    if (!name) return "invalidArgument";
#ifdef B1_MAINTENANCE
    if (b1_maintenance_active()) return "busy";
#endif
    if (!pc_site_enabled()) return "siteDisabled";
    if (strcmp(name, "Freq") == 0 || strcmp(name, "freq") == 0) {
        if (value < -1) return "invalidArgument";
        s_next_manual_frequency = value;
        return NULL;
    }
    int index = pc_timing_field_index(name);
    if (index < 0) return "invalidTiming";
    if (value < 0 || value > UINT32_MAX) return "invalidArgument";
    if (pc_test_service_busy() || pc_power_service_busy() || pc_power_reply_pending() || handoff_mcu_busy())
        return "busy";
    const char *error = rk_task_set_timing(pc_timing_command((unsigned)index), (uint32_t)value);
    /* 写入可能改变当前RK配置，下一次正式带电源参数的测试须重新准备。 */
    if (!error) pc_power_service_invalidate();
    return error;
}

/* 本地串口与PC共用唯一TCP业务上下文，避免跨任务检查busy后再操作电源的竞争。
 * 只复用PREPARE_SLT的冷启动/Boot步骤，不建立SLT测试占用，也不等待RK心跳。
 */
static void poll_console_power(void)
{
    business_error_t error;
    if (s_console_power != LOG_CONSOLE_POWER_NONE) {
        pc_power_action_t action = s_console_power == LOG_CONSOLE_POWER_END_RK ? PC_POWER_OFF : PC_POWER_PREPARE_SLT;
        if (pc_power_service_take(action, &error)) {
            log_console_complete_power_request(business_error_name(error));
            s_console_power = LOG_CONSOLE_POWER_NONE;
        }
        return;
    }
    log_console_power_request_t request = log_console_take_power_request();
    if (request == LOG_CONSOLE_POWER_NONE) return;
#ifdef B1_MAINTENANCE
    if (b1_maintenance_active()) {
        log_console_complete_power_request("busy");
        return;
    }
#endif
    if (!pc_site_enabled()) {
        log_console_complete_power_request("siteDisabled");
        return;
    }
    if (!handoff_mcu_power_allowed(request == LOG_CONSOLE_POWER_END_RK)) {
        log_console_complete_power_request("busy");
        return;
    }
    if (pc_test_service_busy() || pc_power_service_busy() || pc_power_reply_pending() || rk_task_set_pending()) {
        log_console_complete_power_request("busy");
        return;
    }
    pc_power_target_t target = {
        .memory_type = request == LOG_CONSOLE_POWER_START_LPDDR4 ? DDR_MEMORY_LPDDR4 : DDR_MEMORY_LPDDR4X,
        .boot_mode = BOOT_MODE_FSPI_M1,
        .manual_boot = 1U,
        .manual_frequency = s_next_manual_frequency,
    };
    int starting = request != LOG_CONSOLE_POWER_END_RK;
    const int16_t nominal[DDR_RAIL_COUNT] = {0};
    if (starting && ddr_power_build_step_targets(target.memory_type, nominal, target.mv) != IF_OK) {
        log_console_complete_power_request("invalidArgument");
        return;
    }
    error = pc_power_service_start(starting ? PC_POWER_PREPARE_SLT : PC_POWER_OFF, starting ? &target : NULL, 1U);
    if (error) log_console_complete_power_request(business_error_name(error));
    else {
        if (starting) s_next_manual_frequency = -1;
        s_console_power = request;
    }
}
/* 调试文字命令在业务所属任务执行，回复直接送回原调试端。 */
static void handle_console_debug(char *command, char *reply, size_t capacity)
{
    if (strcmp(command, "test status") == 0) {
        pc_test_format_status(reply, capacity);
        return;
    }
    char *name = command + 4U; /* 控制台只交付完整的set行或test status。 */
    char *number = strchr(name, ' ');
    int64_t value;
    if (number) *number++ = '\0';
    int frequency = strcmp(name, "freq") == 0 || strcmp(name, "Freq") == 0;
    if (!number || !*name || !pc_timing_integer(number, frequency, &value) || value < -1) {
        (void)snprintf(reply, capacity, "\r\n[RK TIMING] invalidArgument; use: set <timing|freq> <decimal>\r\n");
        return;
    }
    const char *error = debug_set(name, value);
    const char *status = error ? error : (frequency ? "next manual start" : "queued");
    (void)snprintf(reply, capacity, "\r\n[RK TIMING] set %s %s %s\r\n", name, number, status);
}

void console_test_poll(void)
{
    log_console_service_debug(handle_console_debug);
    poll_console_power();
    char name[LOG_CONSOLE_FUNC_NAME_SIZE];
    if (log_console_take_func(name)) {
        business_error_t error =
#ifdef B1_MAINTENANCE
            b1_maintenance_active() ||
#endif
                    pc_power_reply_pending() || s_console_power != LOG_CONSOLE_POWER_NONE
                ? BUSINESS_BUSY
                : pc_test_service_start_console_func(name);
        if (error) {
            char reply[128];
            const char *hint = error == BUSINESS_POWER_OFF   ? "; use start rk <LPDDR4|LPDDR4X>"
                               : error == BUSINESS_NOT_READY ? "; check SPL ready"
                                                             : "";
            (void)snprintf(reply, sizeof(reply), "\r\n[func] %s failed: %s%s\r\n", name, business_error_name(error),
                           hint);
            log_console_complete_func(reply);
        }
    }
}

bool console_test_power_pending(void)
{
    return s_console_power != LOG_CONSOLE_POWER_NONE;
}

void console_test_cancel_power(void)
{
    if (console_test_power_pending()) {
        log_console_complete_power_request("cancelled");
        s_console_power = LOG_CONSOLE_POWER_NONE;
    }
}

bool console_test_take_stop(void)
{
    if (!log_console_take_force_off()) return false;
#ifdef B1_MAINTENANCE
    business_error_t error = b1_maintenance_active() ? BUSINESS_BUSY : pc_test_service_stop_console();
#else
    business_error_t error = pc_test_service_stop_console();
#endif
    if (error) log_console_complete_force_off(business_error_name(error));
    return error == BUSINESS_OK;
}
#endif
