#include "FreeRTOS.h"
#include "queue.h"
#include "pc_session.h"
/* Single-threaded QEMU ports for tests that drive the real PC dispatcher, power
 * sequencer, RK link, and round/site state machines. Each suite starts at reset. */
#include "pc_dispatch.h"
#include "pc_test_service.h"
#include "test_execution.h"
#include "pc_site_control.h"
#include "pc_power_service.h"
#include "pc_tester_info.h"
#include "monitor_task.h"
#include "ddr_power.h"
#include "rk_link.h"
#include "rk_task_control.h"
#include "rk_ddr_capacity.h"
#include "handoff_mcu.h"
#include "b1_maintenance.h"
#include "b2_service.h"
#include "result_led.h"
#include "log_console.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define S1(x) #x
#define S(x) S1(x)
#define CHECK(c)                                                                                                       \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            message(__FILE__ ":" S(__LINE__) " ");                                                                     \
            fail(#c "\n");                                                                                             \
        }                                                                                                              \
    } while (0)
#define TEST_MATS_COMMAND 0x91U
#define BASE_REQUEST "\"algorithmIndex\":37,\"TimingParameters\":{},\"reboot\":false,"
#define TEST_POWER "\"power\":{\"memoryType\":\"LPDDR4X\",\"vdd1\":\"1800\",\"vdd2\":\"1100\",\"vddq\":\"600\"},"
#define START_JSON                                                                                                     \
    "{" BASE_REQUEST "\"algorithmType\":\"functional\",\"algorithmName\":\"mats\",\"power\":null,\"bootMode\":null}"
#define COLD_START                                                                                                     \
    "{" BASE_REQUEST TEST_POWER "\"algorithmType\":\"functional\",\"algorithmName\":\"mats\",\"bootMode\":\"emmc\"}"
#define SLT_START                                                                                                      \
    "{\"algorithmType\":\"slt\",\"algorithmName\":\"memtest86\",\"algorithmIndex\":null," TEST_POWER                   \
    "\"TimingParameters\":{},\"reboot\":false,\"bootMode\":\"emmc\"}"

static uint32_t mock_tick = 1000;
static pwr_ctrl_state_t mock_power_state;
static pwr_ctrl_result_t power_failure;
static unsigned power_on_calls, power_off_calls, queue_calls;
static int power_fixture, response_ready, readback_held, readback_deferred, startup_ready;
static unsigned readback_arms, readback_settings_done, readback_waits;
static int stop_requested, stop_ready;
static uint8_t b2_site, site_ready_led = 1U;
static uint32_t visible_leds = 7U;
static result_led_state_t led_states[RESULT_LED_TARGET_COUNT];
static rk_request_t queued_request;
static rk_response_t queued_response;
static const char site_label[] = "SITE-7";
static struct {
    uint32_t reserved;
    int prepared;
    handoff_slt_status_t status;
} handoff_test;
static const char *console_error;
static log_console_power_request_t console_power;
static const char *console_debug_line;
static char console_debug_reply[192];
static unsigned console_timing_writes;
static uint16_t console_timing_command;
static uint32_t console_timing_value;
static idd_stats_t stats;
#define FIXTURE_REQUEST_QUEUE ((QueueHandle_t)1)
#define FIXTURE_RESPONSE_QUEUE ((QueueHandle_t)2)

QueueHandle_t xQueueGenericCreate(UBaseType_t count, UBaseType_t size, uint8_t type)
{
    if (count != 8U || type != queueQUEUE_TYPE_BASE) return NULL;
    if (size == sizeof(rk_request_t)) return FIXTURE_REQUEST_QUEUE;
    return size == sizeof(rk_response_t) ? FIXTURE_RESPONSE_QUEUE : NULL;
}

static void message(const char *text)
{
    register unsigned op __asm__("r0") = 4;
    register const char *arg __asm__("r1") = text;
    __asm__ volatile("bkpt 0xAB" : "+r"(op), "+r"(arg) : : "memory");
}
static _Noreturn void finish(unsigned status)
{
    const uint32_t block[] = {0x20026, status};
    register unsigned op __asm__("r0") = 0x20;
    register const uint32_t *arg __asm__("r1") = block;
    __asm__ volatile("bkpt 0xAB" : "+r"(op), "+r"(arg) : : "memory");
    for (;;) {
    }
}
static _Noreturn void fail(const char *text)
{
    message(text);
    finish(1);
}
void test_abort(void)
{
    fail("QEMU CPU exception\n");
}

/* Each send copies a value, increments the observable count, and leaves the last
 * request inspectable. A receive succeeds only for an explicitly injected event. */
void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}
uint32_t HAL_GetTick(void)
{
    return mock_tick;
}
BaseType_t xQueueGenericSend(QueueHandle_t queue, const void *data, TickType_t ticks, BaseType_t direction)
{
    CHECK(queue == FIXTURE_REQUEST_QUEUE && ticks == 0 && direction == queueSEND_TO_BACK);
    queued_request = *(const rk_request_t *)data;
    ++queue_calls;
    return pdTRUE;
}
BaseType_t xQueueReceive(QueueHandle_t queue, void *data, TickType_t ticks)
{
    CHECK(queue == FIXTURE_RESPONSE_QUEUE && !ticks);
    if (!response_ready) return pdFALSE;
    *(rk_response_t *)data = queued_response;
    response_ready = 0;
    return pdTRUE;
}

int b1_maintenance_active(void)
{
    return 0;
}
int b1_maintenance_admission_requested(void)
{
    return 0;
}
void b1_maintenance_decide(int idle)
{
    (void)idle;
    fail("unexpected maintenance admission\n");
}

int pc_tester_info_load(fru_info_t *out)
{
    memset(out, 0, sizeof(*out));
    memcpy(out->site_label, site_label, sizeof(site_label));
    return 0;
}
uint8_t b2_service_tester_id(void)
{
    return b2_site ? 2U : 0U;
}
uint8_t b2_service_site_id(void)
{
    return b2_site;
}
uint8_t b2_service_thermal_modes(uint8_t modes[3])
{
    memset(modes, 0, 3);
    return 0;
}
HAL_StatusTypeDef result_led_get_all(result_led_state_t out[3])
{
    memcpy(out, led_states, sizeof(led_states));
    return HAL_OK;
}
HAL_StatusTypeDef result_led_set_all(const result_led_state_t in[3])
{
    memcpy(led_states, in, sizeof(led_states));
    return HAL_OK;
}
void result_led_set_site(uint8_t enabled, uint32_t mask)
{
    site_ready_led = enabled;
    visible_leds = mask;
}

pwr_ctrl_state_t pwr_ctrl_get_state(void)
{
    return mock_power_state;
}
uint8_t pwr_ctrl_is_configured(void)
{
    return power_fixture;
}
pwr_ctrl_result_t monitor_request_training_power_on(ddr_memory_type_t type, const uint16_t mv[3], uint32_t now)
{
    CHECK(power_fixture && now == mock_tick && mock_power_state == PWR_CTRL_STATE_OFF);
    CHECK(ddr_power_configure_training(type, mv) == IF_OK);
    ++power_on_calls;
    mock_power_state = PWR_CTRL_STATE_WAIT_FIRST_RAIL;
    return PWR_CTRL_OK;
}
pwr_ctrl_result_t monitor_request_power_off(uint32_t now)
{
    CHECK(now == mock_tick);
    ++power_off_calls;
    if (power_failure != PWR_CTRL_OK) return power_failure;
    if (mock_power_state != PWR_CTRL_STATE_OFF) mock_power_state = PWR_CTRL_STATE_WAIT_SECOND_RAIL_OFF;
    return PWR_CTRL_OK;
}
monitor_boot_result_t monitor_set_boot_mode(boot_mode_t mode)
{
    CHECK(mock_power_state == PWR_CTRL_STATE_OFF && mode < BOOT_MODE_COUNT);
    return MONITOR_BOOT_OK;
}
monitor_boot_result_t monitor_get_boot_mode(boot_mode_t *mode, uint16_t *mv)
{
    (void)mode;
    (void)mv;
    fail("unexpected Boot query\n");
}
pwr_ctrl_result_t monitor_apply_ddr_config(ddr_memory_type_t type, const int16_t steps[3])
{
    (void)type;
    (void)steps;
    fail("unexpected DDR write\n");
}
int monitor_idd_start(uint32_t duration, uint32_t minimum)
{
    return idd_stats_begin(&stats, mock_tick, duration, minimum);
}
void monitor_idd_finish(void)
{
    idd_stats_finish(&stats);
}
void monitor_idd_cancel(void)
{
    idd_stats_cancel(&stats);
}
int monitor_idd_get(idd_stats_t *out)
{
    *out = stats;
    return 1;
}
static unsigned result_snapshot_reads;
int monitor_func_result_get(idd_stats_t *out)
{
    ++result_snapshot_reads;
    *out = stats;
    return 1;
}
int monitor_get_latest(monitor_snapshot_t *out)
{
    memset(out, 0, sizeof(*out));
    return 1;
}
void monitor_voltage_cal_freeze(int freeze)
{
    (void)freeze;
}

int rk_link_progress_percent(uint32_t cookie, uint16_t command)
{
    (void)cookie;
    (void)command;
    return -1;
}
int rk_task_set_pending(void)
{
    return 0;
}
void rk_task_stop_begin(void)
{
    stop_requested = 1;
    stop_ready = 0;
}
void rk_task_stop_end(void)
{
    CHECK(stop_ready);
    stop_requested = stop_ready = 0;
}
int rk_task_stop_ready(void)
{
    return stop_ready;
}
int rk_task_stopping(void)
{
    return stop_requested;
}
void rk_timing_readback_arm(int defer)
{
    ++readback_arms;
    readback_deferred = defer;
    startup_ready = 0;
}
void rk_timing_readback_settings_done(void)
{
    ++readback_settings_done;
}
int rk_timing_readback_busy(void)
{
    ++readback_waits;
    return readback_held;
}
void rk_timing_readback_cancel(void)
{
    readback_held = 0;
}
int rk_timing_startup_ready(void)
{
    return startup_ready;
}
int rk_task_handoff_idle(void)
{
    return !response_ready;
}
const char *rk_task_set_timing(uint16_t cmd, uint32_t value)
{
    CHECK(console_debug_line);
    ++console_timing_writes;
    console_timing_command = cmd;
    console_timing_value = value;
    return NULL;
}

int handoff_mcu_busy(void)
{
    return handoff_test.reserved != 0;
}
int handoff_mcu_power_allowed(int off)
{
    return off || !handoff_test.reserved;
}
int handoff_slt_begin(uint32_t cookie)
{
    CHECK(cookie && !handoff_test.reserved);
    handoff_test.reserved = cookie;
    handoff_test.prepared = 0;
    handoff_test.status = HANDOFF_SLT_WAITING;
    return 1;
}
int handoff_slt_prepared(uint32_t cookie)
{
    CHECK(cookie == handoff_test.reserved);
    handoff_test.prepared = 1;
    return 1;
}
handoff_slt_status_t handoff_slt_status(uint32_t cookie)
{
    CHECK(cookie);
    return handoff_test.status;
}
int handoff_slt_cancel(uint32_t cookie)
{
    if (handoff_test.prepared || cookie != handoff_test.reserved) return 0;
    handoff_test.reserved = 0;
    return 1;
}
void handoff_mcu_stop(void) {}

static char trace_text[2048];
static int capture_trace;
static inline void trace_capture_begin(void)
{
    trace_text[0] = 0;
    capture_trace = 1;
}
static inline const char *trace_capture_text(void)
{
    return trace_text;
}
static inline void trace_capture_stop(void)
{
    capture_trace = 0;
}
size_t log_console_write(const char *text, size_t length)
{
    size_t used = strlen(trace_text);
    if (capture_trace && length < sizeof(trace_text) - used) {
        memcpy(trace_text + used, text, length);
        trace_text[used + length] = 0;
    }
    return length;
}
void log_console_write_record(const char *text, size_t length)
{
    (void)log_console_write(text, length);
}
int log_console_mcu_selected(void)
{
    return 1;
}
void log_console_set_site_enabled(uint8_t enabled)
{
    (void)enabled;
}
void log_console_service_debug(log_console_debug_handler_t handler)
{
    if (!console_debug_line) return;
    char line[96];
    CHECK(strlen(console_debug_line) < sizeof(line));
    strcpy(line, console_debug_line);
    handler(line, console_debug_reply, sizeof(console_debug_reply));
    console_debug_line = NULL;
}
int log_console_take_force_off(void)
{
    return 0;
}
void log_console_complete_force_off(const char *error)
{
    (void)error;
}
int log_console_take_func(char name[LOG_CONSOLE_FUNC_NAME_SIZE])
{
    (void)name;
    return 0;
}
void log_console_complete_func(const char *text)
{
    (void)text;
}
log_console_power_request_t log_console_take_power_request(void)
{
    log_console_power_request_t req = console_power;
    console_power = LOG_CONSOLE_POWER_NONE;
    return req;
}
void log_console_complete_power_request(const char *error)
{
    console_error = error;
}
static inline void console_command(log_console_power_request_t req)
{
    console_error = NULL;
    console_power = req;
    pc_dispatch_poll();
}

static void step_power(uint32_t ms)
{
    mock_tick += ms;
    pc_dispatch_poll();
}
static void configure_power(void)
{
    const pc_power_config_t config = {
        .transition_timeout_ms = 100, .ready_timeout_ms = 200, .off_hold_ms = 10, .boot_settle_ms = 5};
    const pc_power_rk_adapter_t ready = {rk_link_ready_begin, rk_link_ready_poll};
    CHECK(!pc_test_service_busy() && !pc_power_service_busy());
    mock_power_state = PWR_CTRL_STATE_OFF;
    CHECK(pc_power_service_configure(&config, &ready) == 0);
}
static cJSON *decode(const pc_dispatch_response_t *response, uint16_t command, uint32_t sequence)
{
    const uint8_t *p = response->data;
    CHECK(response->length >= PC_PROTOCOL_HEADER_SIZE);
    uint32_t length = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
    CHECK(length == response->length && p[4] == 0U && p[5] == 1U && p[6] == 0U && p[7] == 8U);
    CHECK(p[8] == 0U && p[9] == 0U && p[16] == 0U && p[17] == 0U);
    CHECK((((uint16_t)p[10] << 8) | p[11]) == command);
    CHECK((((uint32_t)p[12] << 24) | ((uint32_t)p[13] << 16) | ((uint32_t)p[14] << 8) | p[15]) == sequence);
    cJSON *body = NULL;
    CHECK(pc_json_parse_object(p + 18U, response->length - 18U, &body, NULL) == PC_JSON_OK);
    /* 所有响应共用此检查；模拟来源不作为PC JSON的额外字段输出。 */
    CHECK(cJSON_GetObjectItemCaseSensitive(body, "simulation") == NULL);
    return body;
}
static void string_is(const cJSON *body, const char *name, const char *expected)
{
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(body, name);
    if (!cJSON_IsString(value) || strcmp(value->valuestring, expected) != 0) {
        char *actual = cJSON_PrintUnformatted(body);
        message(name);
        message(" expected ");
        message(expected);
        message(", got ");
        fail(actual ? actual : "<allocation failed>");
    }
}
static void number_is(const cJSON *body, const char *name, uint32_t expected)
{
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(body, name);
    CHECK(cJSON_IsNumber(value) && value->valuedouble == (double)expected);
}

static int dispatch(uint16_t command, const char *json, uint32_t sequence, pc_dispatch_response_t *response)
{
    const pc_protocol_frame_t request = {.command_id = command,
                                         .service_id = 0U,
                                         .sequence = 99U,
                                         .json = (const uint8_t *)json,
                                         .json_length = (uint32_t)strlen(json)};
    return pc_dispatch_handle(&request, sequence, response);
}

static void inject_mask(rk_response_status_t status, uint8_t mask, uint64_t first, uint64_t second)
{
    CHECK(!response_ready);
    memset(&queued_response, 0, sizeof(queued_response));
    queued_response.cookie = queued_request.cookie;
    queued_response.sequence = UINT64_C(0xAABBCCDDEEFF0011);
    queued_response.status = status;
    queued_response.result.failed = mask != 0U;
    queued_response.result.elapsed_ms = UINT64_C(42000);
    queued_response.result.command_id = queued_request.command_id;
    for (unsigned n = 0U; n < 2U; ++n) {
        uint8_t die = 1U - n;
        if ((mask & (1U << die)) == 0U) continue;
        rk_failure_detail_t *failure = &queued_response.result.failures[queued_response.result.failure_count++];
        failure->die = die;
        failure->error_address = die == 0U ? first : second;
    }
    response_ready = 1;
}
static void round_command(uint16_t command, const char *json, const char *status, const char *error)
{
    pc_dispatch_response_t response;
    CHECK(dispatch(command, json, 77U, &response) == PC_DISPATCH_RESPONSE_READY);
    cJSON *body = decode(&response, PC_COMMAND_COMMAND_RESP, 77U);
    number_is(body, "requestCommandId", command);
    string_is(body, "status", status);
    if (error) string_is(body, "errorCode", error);
    else CHECK(!cJSON_GetObjectItemCaseSensitive(body, "errorCode"));
    if (command == PC_COMMAND_SLT_START || command == PC_COMMAND_SLT_RESULT) {
        CHECK(cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(body, "algorithmIndex")));
    } else if (command == PC_COMMAND_START_TEST || command == PC_COMMAND_PARA_START) {
        if (!error) {
            cJSON *request = cJSON_Parse(json);
            const cJSON *index = cJSON_GetObjectItemCaseSensitive(request, "algorithmIndex");
            CHECK(cJSON_IsNumber(index));
            number_is(body, "algorithmIndex", (uint32_t)index->valuedouble);
            cJSON_Delete(request);
        }
    } else {
        CHECK(cJSON_GetObjectItemCaseSensitive(body, "algorithmIndex") == NULL);
    }
    cJSON_Delete(body);
}

static void observe_round_chip_info(unsigned mib)
{
    const char type[] = "LPDDR4X, test\n";
    rk_ddr_capacity_observe(false, NULL, 0);
    rk_ddr_capacity_observe(true, (const uint8_t *)type, sizeof(type) - 1);
    for (unsigned channel = 0; channel < 4; ++channel) {
        char line[48];
        int size = snprintf(line, sizeof(line), "channel[%u] Size=%uMB\n", channel, mib);
        rk_ddr_capacity_observe(true, (const uint8_t *)line, size);
    }
}

static void deliver_round_chip_info(unsigned mib)
{
    observe_round_chip_info(mib);
    pc_dispatch_response_t response;
    CHECK(pc_dispatch_next_response(82, &response) == PC_DISPATCH_RESPONSE_READY);
    cJSON_Delete(decode(&response, PC_COMMAND_CHIP_INFO, 82));
    pc_dispatch_response_sent(response.command_id);
}

static void round_begin(void)
{
    round_command(PC_COMMAND_ROUND_BEGIN, "{}", "completed", NULL);
    deliver_round_chip_info(2048);
}
