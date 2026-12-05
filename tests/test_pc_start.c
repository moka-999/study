/* 在QEMU执行正式0103解析、分发和组帧；硬件入口一旦被调用立即判失败。 */
#include "pc_dispatch.h"
#include "pc_result_delivery.h"
#include "pac1934.h"
#include "pc_command_response.h"
#include "pc_test_message.h"
#include "pc_tester_info.h"
#include "pc_test_service.h"
#include "test_execution.h"
#include "pc_power_service.h"
#include "pc_site_control.h"
#include "handoff_mcu.h"
#include "rk_task_control.h"
#include "b1_maintenance.h"
#include "log_console.h"
#include "monitor_task.h"
#include "ddr_power.h"
#include "result_led.h"
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define S1(x) #x
#define S(x) S1(x)
#define CHECK(c) do { if (!(c)) fail("FAIL " S(__LINE__) ": " #c "\n"); } while (0)
#define VALID_JSON                                                                                                     \
    "{\"algorithmType\":\"functional\",\"algorithmName\":\"gtest-rand\",\"TimingParameters\":{},\"algorithmIndex\":1," \
    "\"power\":{\"memoryType\":\"LPDDR4X\",\"vdd1\":\"1800\",\"vdd2\":\"1100\",\"vddq\":\"600\"},\"reboot\":true,"     \
    "\"bootMode\":\"emmc\"}"
static int maintenance_active;
static unsigned start_calls;
static uint32_t last_index;
static int query_monitor;
static int testing_boot;
static unsigned boot_writes;
static unsigned power_invalidations;
static boot_mode_t last_boot;
static const char *const expected_boot_names[] = {"usbMaskrom", "sdCard", "emmc",  "fspiM0",
                                                  "fspiM1",     "fspiM2", "emmcSd"};
_Static_assert(sizeof(expected_boot_names) / sizeof(expected_boot_names[0]) == BOOT_MODE_COUNT, "Boot wire contract");

/* 离线测试使用newlib有界堆；正式固件仍使用FreeRTOS堆。 */
void *_sbrk(ptrdiff_t increment)
{
    static uint64_t heap[8192];
    static ptrdiff_t used;
    if (increment < -used || increment > (ptrdiff_t)sizeof(heap) - used) return (void *)-1;
    void *result = (uint8_t *)heap + used;
    used += increment;
    return result;
}
static void message(const char *text)
{
    register uint32_t r0 __asm__("r0") = 4U;
    register const char *r1 __asm__("r1") = text;
    __asm__ volatile("bkpt 0xAB" : "+r"(r0), "+r"(r1) : : "memory");
}
static _Noreturn void finish(uint32_t code)
{
    const uint32_t block[] = {0x20026U, code};
    register uint32_t r0 __asm__("r0") = 0x20U;
    register const uint32_t *r1 __asm__("r1") = block;
    __asm__ volatile("bkpt 0xAB" : "+r"(r0), "+r"(r1) : : "memory");
    for (;;) { }
}
static _Noreturn void fail(const char *text) { message(text); finish(1U); }
void test_abort(void) { fail("FAIL CPU exception\n"); }
/* These fixtures expose admission state; no real peripherals run on the MPS2. */
int b1_maintenance_active(void)
{
    return maintenance_active;
}
int pc_test_service_busy(void)
{
    return 0;
}
int pc_power_service_busy(void)
{
    return 0;
}
int pc_site_enabled(void)
{
    return 1;
}
int handoff_mcu_busy(void)
{
    return 0;
}
int rk_task_set_pending(void)
{
    return 0;
}

pc_dispatch_result_t pc_test_service_start(uint16_t command, const pc_test_start_view_t *start, uint32_t sequence,
                                           pc_dispatch_response_t *response)
{
    CHECK(command == PC_COMMAND_START_TEST && sequence == 17U && response);
    last_index = start->algorithm_index;
    ++start_calls;
    return PC_DISPATCH_NO_RESPONSE; /* record the service call, leave orchestration to its own test */
}

uint32_t HAL_GetTick(void) { if (query_monitor) return 1000U; fail("FAIL unexpected HAL_GetTick\n"); }
pwr_ctrl_state_t pwr_ctrl_get_state(void) { fail("FAIL unexpected power access\n"); }
monitor_boot_result_t monitor_set_boot_mode(boot_mode_t mode)
{
    CHECK(testing_boot);
    last_boot = mode;
    ++boot_writes;
    return MONITOR_BOOT_OK;
}
monitor_boot_result_t monitor_get_boot_mode(boot_mode_t *mode, uint16_t *mv)
{
    CHECK(testing_boot);
    *mode = last_boot;
    *mv = 1234U; /* A distinguishable mock readback, forwarded unchanged. */
    return MONITOR_BOOT_OK;
}
pwr_ctrl_result_t monitor_apply_ddr_config(ddr_memory_type_t type, const int16_t steps[3])
{ (void)type; (void)steps; fail("FAIL DDR write\n"); }
int monitor_get_latest(monitor_snapshot_t *out)
{
    if (!query_monitor) fail("FAIL monitor access\n");
    memset(out, 0, sizeof(*out));
    out->timestamp_ms = 950U;
    out->power_state = PWR_CTRL_STATE_ON;
    out->memory.valid_mask = MEMORY_MONITOR_VALID_VOLTAGE | MEMORY_MONITOR_VALID_IDD;
    const int32_t mv[] = {1800, 1100, 600};
    for (size_t rail = 0U; rail < 3U; rail++) {
        out->memory.voltage_mv[rail] = mv[rail];
        /* 正式PAC换算函数和板级系数均不替换，只模拟已经采集到的寄存器值。 */
        out->memory.idd[rail].current_ua = pac1934_current_ua(0x8000U, PAC1934_RSENSE_B1_UOHM);
        out->memory.idd[rail].power_mw = pac1934_power_mw(0x08000000U, PAC1934_RSENSE_B1_UOHM);
    }
    return 1;
}
/* 采样查询只读空统计，任何其它路径读取统计均立即判失败。 */
int monitor_idd_get(idd_stats_t *out)
{
    if (!query_monitor) fail("FAIL statistics access\n");
    memset(out, 0, sizeof(*out));
    return 1;
}
HAL_StatusTypeDef result_led_set(result_led_target_t target, result_led_state_t state)
{ (void)target; (void)state; fail("FAIL LED write\n"); }
HAL_StatusTypeDef result_led_get_all(result_led_state_t states[3])
{ (void)states; fail("FAIL LED query\n"); }
int pc_tester_info_load(fru_info_t *fru) { (void)fru; fail("FAIL Flash access\n"); }
/* The real command table references these ports. Accidentally reaching any of
 * them from a parser rejection or snapshot query is a test failure. */
void pc_power_service_invalidate(void)
{
    CHECK(testing_boot);
    ++power_invalidations;
}
void log_console_complete_power_request(const char *error)
{
    (void)error;
    fail("FAIL console reply\n");
}
business_error_t pc_test_service_stop(void)
{
    fail("FAIL stop request\n");
}
int handoff_mcu_power_allowed(int off)
{
    (void)off;
    fail("FAIL network handoff\n");
}
business_error_t pc_power_service_start(pc_power_action_t action, const pc_power_target_t *target, uint8_t reboot)
{
    (void)action;
    (void)target;
    (void)reboot;
    fail("FAIL power orchestration\n");
}
business_error_t pc_site_configure(const pc_site_config_t *config, int *deferred)
{
    (void)config;
    (void)deferred;
    fail("FAIL site configure\n");
}
pc_dispatch_result_t pc_test_shmoo_start(const cJSON *root, uint32_t seq, pc_dispatch_response_t *out)
{
    (void)root;
    (void)seq;
    (void)out;
    fail("FAIL Shmoo start\n");
}
pc_dispatch_result_t pc_test_slt_start(const pc_test_start_view_t *view, uint32_t seq, pc_dispatch_response_t *out)
{
    (void)view;
    (void)seq;
    (void)out;
    fail("FAIL SLT start\n");
}
pc_dispatch_result_t pc_test_round_begin(uint32_t seq, pc_dispatch_response_t *out)
{
    (void)seq;
    (void)out;
    fail("FAIL round begin\n");
}
pc_dispatch_result_t pc_test_round_end(uint32_t mask, uint32_t seq, pc_dispatch_response_t *out)
{
    (void)mask;
    (void)seq;
    (void)out;
    fail("FAIL round end\n");
}

static cJSON *base_request(void)
{
    cJSON *root = NULL;
    CHECK(pc_json_parse_object((const uint8_t *)VALID_JSON, strlen(VALID_JSON), &root, NULL) == PC_JSON_OK);
    return root;
}

/* 使用真实分发入口和响应JSON核对错误语义、独立Seq及index回带。 */
static void check_request(cJSON *root, const char *error, int has_index, uint32_t index)
{
    char *json = cJSON_PrintUnformatted(root);
    CHECK(json != NULL);
    pc_protocol_frame_t request = {
        .command_id = PC_COMMAND_START_TEST, .service_id = 0U, .sequence = 99U,
        .json = (const uint8_t *)json, .json_length = (uint32_t)strlen(json)
    };
    pc_dispatch_response_t response;
    unsigned before = start_calls;
    pc_dispatch_result_t result = pc_dispatch_handle(&request, 17U, &response);
    if (!error) {
        CHECK(result == PC_DISPATCH_NO_RESPONSE && start_calls == before + 1U && last_index == index);
        cJSON_free(json);
        cJSON_Delete(root);
        return;
    }
    CHECK(result == PC_DISPATCH_RESPONSE_READY && start_calls == before);
    CHECK(response.data[10] == 0U && response.data[11] == 6U);
    CHECK(response.data[12] == 0U && response.data[13] == 0U &&
          response.data[14] == 0U && response.data[15] == 17U);
    cJSON *body = NULL;
    CHECK(pc_json_parse_object(response.data + 18U, response.length - 18U, &body, NULL) == PC_JSON_OK);
    CHECK(strcmp(cJSON_GetObjectItemCaseSensitive(body, "status")->valuestring, "failed") == 0);
    CHECK(strcmp(cJSON_GetObjectItemCaseSensitive(body, "errorCode")->valuestring, error) == 0);
    CHECK(cJSON_GetObjectItemCaseSensitive(body, "requestCommandId")->valuedouble == 259.0);
    const cJSON *echo = cJSON_GetObjectItemCaseSensitive(body, "algorithmIndex");
    CHECK(has_index ? cJSON_IsNumber(echo) && echo->valuedouble == (double)index : echo == NULL);
    CHECK(ddr_power_get_memory_type() == DDR_MEMORY_LPDDR4X);
    CHECK(ddr_power_get_mv(DDR_RAIL_VDD1) == 1800U && ddr_power_get_mv(DDR_RAIL_VDD2) == 1100U &&
          ddr_power_get_mv(DDR_RAIL_VDDQ) == 600U);
    cJSON_Delete(body);
    cJSON_free(json);
    cJSON_Delete(root);
}

static void replace(cJSON *root, const char *key, cJSON *value)
{
    CHECK(value && cJSON_ReplaceItemInObjectCaseSensitive(root, key, value));
}

/* 穷举两种内存、每轨256个原生码，直接执行正式JSON解析和共享电压换算。 */
static void test_native_power_mv(void)
{
    const char *const types[] = {"LPDDR4", "LPDDR4X"};
    const char *const keys[] = {"vdd1", "vdd2", "vddq"};
    const int16_t minimum_steps[2][3] = {{-100, -140, -140}, {-100, -140, -40}};
    const uint16_t nominal[2][3] = {{1800U, 1100U, 1100U}, {1800U, 1100U, 600U}};
    const uint16_t minimum[] = {800U, 400U, 400U};
    const uint16_t step_mv[] = {10U, 5U, 5U};
    for (unsigned type = 0U; type < 2U; ++type) {
        for (unsigned rail = 0U; rail < 3U; ++rail) {
            cJSON *root = base_request();
            cJSON *power = cJSON_GetObjectItemCaseSensitive(root, "power");
            replace(power, "memoryType", cJSON_CreateString(types[type]));
            replace(power, "vddq", cJSON_CreateString(type == 0U ? "1100" : "600"));
            cJSON *number = cJSON_GetObjectItemCaseSensitive(power, keys[rail]);
            char text[16];
            pc_test_start_view_t view;
            for (unsigned code = 0U; code < 256U; ++code) {
                int16_t step = (int16_t)(minimum_steps[type][rail] + (int)code);
                snprintf(text, sizeof(text), "%u", minimum[rail] + code * step_mv[rail]);
                CHECK(cJSON_SetValuestring(number, text));
                CHECK(pc_test_start_parse(root, &view) == PC_TEST_JSON_OK);
                CHECK(view.power_steps[rail] == step);
                for (unsigned other = 0U; other < 3U; ++other) {
                    CHECK(view.target_mv[other] == (other == rail ?
                        minimum[rail] + code * step_mv[rail] : nominal[type][other]));
                }
            }
            /* 上下边界各越1档必须拒绝，失败不能交付部分目标给业务层。 */
            const uint16_t invalid[] = {(uint16_t)(minimum[rail] - step_mv[rail]),
                                        (uint16_t)(minimum[rail] + 256U * step_mv[rail]),
                                        (uint16_t)(nominal[type][rail] - 1U),
                                        (uint16_t)(nominal[type][rail] + 1U)};
            for (unsigned i = 0U; i < 4U; ++i) {
                snprintf(text, sizeof(text), "%u", invalid[i]);
                CHECK(cJSON_SetValuestring(number, text));
                memset(&view, 0xA5, sizeof(view));
                pc_test_start_view_t before = view;
                CHECK(pc_test_start_parse(root, &view) != PC_TEST_JSON_OK);
                CHECK(memcmp(&view, &before, sizeof(view)) == 0);
                const char *memory_type = "unchanged";
                int16_t steps[] = {1, 2, 3};
                uint16_t mv[] = {11, 22, 33};
                CHECK(pc_power_parse(power, &memory_type, steps, mv) != PC_TEST_JSON_OK);
                CHECK(strcmp(memory_type, "unchanged") == 0 && steps[0] == 1 && steps[1] == 2 && steps[2] == 3);
                CHECK(mv[0] == 11 && mv[1] == 22 && mv[2] == 33);
            }
            cJSON_Delete(root);
        }
    }
    message("PASS: string mV, 1536 exact targets, range/grid rejection and unchanged outputs\n");
}

static cJSON *dispatch_body(uint16_t command, const char *json, uint16_t expected_reply)
{
    pc_protocol_frame_t request = {
        .command_id = command, .sequence = 99U, .json = (const uint8_t *)json, .json_length = (uint32_t)strlen(json)};
    pc_dispatch_response_t response;
    CHECK(pc_dispatch_handle(&request, 0x12345678U, &response) == PC_DISPATCH_RESPONSE_READY);
    CHECK(response.command_id == expected_reply && response.length > PC_PROTOCOL_HEADER_SIZE);
    const uint8_t *p = response.data;
    uint32_t length = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
    const uint8_t version_flag_service[] = {0, 1, 0, 8, 0, 0};
    const uint8_t sequence_reserved[] = {0x12, 0x34, 0x56, 0x78, 0, 0};
    CHECK(length == response.length && memcmp(p + 4, version_flag_service, sizeof(version_flag_service)) == 0);
    CHECK(((p[10] << 8) | p[11]) == expected_reply &&
          memcmp(p + 12, sequence_reserved, sizeof(sequence_reserved)) == 0);
    cJSON *body = NULL;
    CHECK(pc_json_parse_object(response.data + PC_PROTOCOL_HEADER_SIZE, response.length - PC_PROTOCOL_HEADER_SIZE,
                               &body, NULL) == PC_JSON_OK);
    return body;
}

static void test_boot_mode_names(void)
{
    testing_boot = 1;
    for (unsigned i = 0; i < BOOT_MODE_COUNT; ++i) {
        boot_mode_t parsed = BOOT_MODE_COUNT;
        const char *canonical = pc_boot_mode_name((boot_mode_t)i);
        CHECK(canonical && strcmp(canonical, expected_boot_names[i]) == 0);
        CHECK(pc_boot_mode_parse(canonical, &parsed) == 0 && parsed == (boot_mode_t)i);

        char json[64];
        snprintf(json, sizeof(json), "{\"bootMode\":\"%s\"}", expected_boot_names[i]);
        cJSON *set = dispatch_body(PC_COMMAND_SET_BOOT_MODE, json, PC_COMMAND_COMMAND_RESP);
        CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(set, "status")), "completed") == 0);
        CHECK(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(set, "requestCommandId")) ==
              PC_COMMAND_SET_BOOT_MODE);
        CHECK(!cJSON_GetObjectItemCaseSensitive(set, "algorithmIndex") &&
              !cJSON_GetObjectItemCaseSensitive(set, "errorCode"));
        CHECK(boot_writes == i + 1U && power_invalidations == i + 1U && last_boot == parsed);
        cJSON_Delete(set);
        cJSON *query = dispatch_body(PC_COMMAND_QUERY_BOOT_MODE, "{}", PC_COMMAND_BOOT_MODE_RESP);
        CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(query, "bootMode")),
                     expected_boot_names[i]) == 0);
        CHECK(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(query, "targetMv")) == 1234);
        cJSON_Delete(query);
    }
    boot_mode_t unchanged = BOOT_MODE_FSPI_M1;
    CHECK(pc_boot_mode_name(BOOT_MODE_COUNT) == NULL && pc_boot_mode_name((boot_mode_t)-1) == NULL);
    CHECK(pc_boot_mode_parse(NULL, &unchanged) != 0 && unchanged == BOOT_MODE_FSPI_M1);
    CHECK(pc_boot_mode_parse("EMMC", &unchanged) != 0 && unchanged == BOOT_MODE_FSPI_M1);
    CHECK(pc_boot_mode_parse("emmc", NULL) != 0);
    const char *const invalid[] = {"{}", "{\"bootMode\":null}", "{\"bootMode\":1}", "{\"bootMode\":\"EMMC\"}"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        cJSON *body = dispatch_body(PC_COMMAND_SET_BOOT_MODE, invalid[i], PC_COMMAND_COMMAND_RESP);
        CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "errorCode")), "invalidArgument") ==
              0);
        cJSON_Delete(body);
    }
    CHECK(boot_writes == BOOT_MODE_COUNT && power_invalidations == BOOT_MODE_COUNT);
    last_boot = BOOT_MODE_COUNT;
    cJSON *bad_query = dispatch_body(PC_COMMAND_QUERY_BOOT_MODE, "{}", PC_COMMAND_COMMAND_RESP);
    CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(bad_query, "errorCode")), "executionFailed") ==
          0);
    cJSON_Delete(bad_query);
    testing_boot = 0;
    message("PASS: Boot mode names and 0506/0507 dispatch round trips\n");
}

static void test_command_reply(void)
{
    const struct {
        uint16_t command;
        const char *error;
        int null_index;
    } cases[] = {
        {0xFFFF, "notSupported", 0},
        {PC_COMMAND_POWER_STATUS_RESP, "invalidDirection", 0},
        {PC_COMMAND_SLT_RESULT, "notSupported", 1},
        {PC_COMMAND_SLT_START, "busy", 1},
    };
    maintenance_active = 1;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        cJSON *body = dispatch_body(cases[i].command, "{\"algorithmIndex\":3}", PC_COMMAND_COMMAND_RESP);
        CHECK(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(body, "requestCommandId")) == cases[i].command);
        CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "status")), "failed") == 0);
        CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "errorCode")), cases[i].error) == 0);
        const cJSON *index = cJSON_GetObjectItemCaseSensitive(body, "algorithmIndex");
        CHECK(cases[i].null_index ? cJSON_IsNull(index) : index == NULL);
        cJSON_Delete(body);
    }
    /* Admission reads the schedule index even when the rest of PARA is unavailable. */
    cJSON *busy = dispatch_body(PC_COMMAND_PARA_START, "{\"algorithmIndex\":4294967295}", PC_COMMAND_COMMAND_RESP);
    CHECK(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(busy, "algorithmIndex")) == (double)UINT32_MAX);
    CHECK(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(busy, "errorCode")), "busy") == 0);
    cJSON_Delete(busy);
    maintenance_active = 0;

    const uint32_t stale_index = UINT32_MAX;
    pc_dispatch_response_t shmoo;
    CHECK(pc_command_reply(PC_COMMAND_SHMOO_START, 1U, "failed", "txFailed", &stale_index, &shmoo) ==
          PC_DISPATCH_RESPONSE_READY);
    cJSON *failure = NULL;
    CHECK(pc_json_parse_object(shmoo.data + PC_PROTOCOL_HEADER_SIZE, shmoo.length - PC_PROTOCOL_HEADER_SIZE, &failure,
                               NULL) == PC_JSON_OK);
    CHECK(!cJSON_GetObjectItemCaseSensitive(failure, "algorithmIndex"));
    cJSON_Delete(failure);
    pc_command_result_t result = {.request_command = PC_COMMAND_POWER_ON, .status = "accepted"};
    uint8_t wire[256], guard[sizeof(wire)];
    uint32_t size = 0;
    CHECK(pc_command_response_build(&result, 1U, wire, sizeof(wire), &size) == 0);
    uint32_t exact_size = size;
    CHECK(pc_command_response_build(&result, 1U, wire, exact_size, &size) == 0 && size == exact_size);
    memset(wire, 0xA5, sizeof(wire));
    memcpy(guard, wire, sizeof(wire));
    CHECK(pc_command_response_build(&result, 1U, wire, exact_size - 1U, &size) != 0);
    CHECK(size == 0 && memcmp(wire, guard, sizeof(wire)) == 0);
    message("PASS: 8888 command reply headers, admission index and output capacity\n");
}

extern int test_ddr_voltage(void);

static void test_result_delivery(void)
{
    static const uint8_t snapshot[] = "{\"testStatus\":1,\"voltageMv\":null}";
    const uint16_t reports[] = {PC_COMMAND_TEST_RESULT_REPORT, PC_COMMAND_PARA_RESULT};
    pc_dispatch_response_t frame = {0}, replay;
    for (size_t i = 0; i < sizeof(reports) / sizeof(reports[0]); ++i) {
        frame.command_id = reports[i];
        frame.result_index = 37U;
        CHECK(pc_protocol_build_response(reports[i], UINT32_MAX, snapshot, sizeof(snapshot) - 1, frame.data,
                                         sizeof(frame.data), &frame.length) == 0);
        pc_result_capture(&frame);
        CHECK(pc_result_pending() && pc_result_replay(11U, &replay) == PC_DISPATCH_NO_RESPONSE);
        pc_result_acked(); /* A stale ACK before the whole report enters TCP is insufficient. */
        CHECK(pc_result_pending());
        memset(frame.data, 0xAA, sizeof(frame.data));
        frame.result_index = 99U;
        pc_result_capture(&frame);
        pc_result_disconnected(); /* Partial send: no "sent" event. */
        CHECK(pc_result_replay(1U, &replay) == PC_DISPATCH_RESPONSE_READY);
        pc_result_sent(PC_COMMAND_COMMAND_RESP);
        pc_result_acked();
        CHECK(pc_result_pending());
        pc_result_disconnected(); /* Replay itself may be interrupted again. */
        CHECK(pc_result_replay(0U, &replay) == PC_DISPATCH_RESPONSE_READY);
        CHECK(replay.command_id == reports[i] && replay.result_index == 37U);
        CHECK(replay.length == PC_PROTOCOL_HEADER_SIZE + sizeof(snapshot) - 1);
        CHECK(replay.data[12] == 0 && replay.data[13] == 0 && replay.data[14] == 0 && replay.data[15] == 0);
        CHECK(memcmp(replay.data + PC_PROTOCOL_HEADER_SIZE, snapshot, sizeof(snapshot) - 1) == 0);
        pc_result_sent(reports[i]);
        CHECK(pc_result_replay(2U, &replay) == PC_DISPATCH_NO_RESPONSE);
        pc_result_acked();
        pc_result_disconnected();
        CHECK(!pc_result_pending() && pc_result_replay(1U, &replay) == PC_DISPATCH_NO_RESPONSE);
    }
    pc_result_capture(&replay);
    pc_result_cancel();
    pc_result_disconnected();
    CHECK(!pc_result_pending());
    const uint16_t session_owned[] = {PC_COMMAND_COMMAND_RESP, PC_COMMAND_CHIP_INFO, PC_COMMAND_SHMOO_RESULT};
    for (size_t i = 0; i < sizeof(session_owned) / sizeof(session_owned[0]); ++i) {
        frame.command_id = session_owned[i];
        pc_result_capture(&frame);
        CHECK(!pc_result_pending());
    }
    message("PASS: FUNC/PARA delivery preserves the frozen result through partial sends, reconnects and ACK\n");
}

static void test_business_error_names(void)
{
    static const struct {
        business_error_t error;
        const char *name;
    } cases[] = {{BUSINESS_BUSY, "busy"},
                 {BUSINESS_TIMEOUT, "timeout"},
                 {BUSINESS_INVALID_ARGUMENT, "invalidArgument"},
                 {BUSINESS_INVALID_STATE, "invalidState"},
                 {BUSINESS_NOT_SUPPORTED, "notSupported"},
                 {BUSINESS_NOT_READY, "notReady"},
                 {BUSINESS_NOT_CONFIGURED, "notConfigured"},
                 {BUSINESS_EXECUTION_FAILED, "executionFailed"},
                 {BUSINESS_FLASH_ERROR, "flashError"},
                 {BUSINESS_POWER_OFF, "powerOff"},
                 {BUSINESS_TX_FAILED, "txFailed"},
                 {BUSINESS_SITE_DISABLED, "siteDisabled"},
                 {BUSINESS_CANCELLED, "cancelled"}};
    CHECK(!business_error_name(BUSINESS_OK));
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const char *name = business_error_name(cases[i].error);
        CHECK(name && strcmp(name, cases[i].name) == 0);
    }
}

void test_main(void)
{
    test_business_error_names();
    test_result_delivery();
    int failed_line = test_ddr_voltage();
    if (failed_line) {
        char text[64];
        snprintf(text, sizeof(text), "FAIL test_ddr_voltage.c:%d\n", failed_line);
        fail(text);
    }
    message("PASS: Shmoo, training and TPS register encoding for 768 rail steps\n");
    test_boot_mode_names();
    test_command_reply();
    test_native_power_mv();
    const char *const required[] = {"algorithmType", "algorithmName", "algorithmIndex",  "power",
                                    "reboot",        "bootMode",      "TimingParameters"};
    const char *const power_keys[] = {"memoryType", "vdd1", "vdd2", "vddq"};
    cJSON *root = base_request();
    pc_test_start_view_t view;
    CHECK(pc_test_start_parse(root, &view) == PC_TEST_JSON_OK);
    CHECK(view.target_mv[0] == 1800U && view.target_mv[1] == 1100U && view.target_mv[2] == 600U);
    CHECK(view.reboot == 1U && view.algorithm_index == 1U);
    check_request(root, NULL, 1, 1U);

    /* 三大类、两内存类型及七种Boot均为现有合法枚举，未知算法名不伪造RK编号。 */
    const char *const classes[] = {"functional", "slt", "parametric"};
    for (size_t i = 0U; i < BOOT_MODE_COUNT; i++) {
        root = base_request();
        replace(root, "algorithmType", cJSON_CreateString(classes[i % 3U]));
        replace(root, "bootMode", cJSON_CreateString(expected_boot_names[i]));
        replace(root, "algorithmName", cJSON_CreateString("未约定的算法"));
        replace(root, "reboot", cJSON_CreateBool(0));
        replace(root, "algorithmIndex", cJSON_CreateNumber(i == 0U ? 0.0 : 4294967295.0));
        replace(cJSON_GetObjectItemCaseSensitive(root, "power"), "memoryType", cJSON_CreateString("LPDDR4"));
        replace(cJSON_GetObjectItemCaseSensitive(root, "power"), "vddq", cJSON_CreateString("1100"));
        CHECK(pc_test_start_parse(root, &view) == PC_TEST_JSON_OK && view.target_mv[2] == 1100U && view.reboot == 0U);
        check_request(root, NULL, 1, i == 0U ? 0U : UINT32_MAX);
    }
    for (size_t i = 0U; i < sizeof(required) / sizeof(required[0]); i++) {
        root = base_request();
        cJSON_DeleteItemFromObjectCaseSensitive(root, required[i]);
        check_request(root, "invalidArgument", i != 2U, 1U);
        root = base_request();
        CHECK(cJSON_AddItemToObject(root, required[i], cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(root, required[i]), 1)));
        check_request(root, "invalidArgument", i != 2U, 1U);
        root = base_request();
        replace(root, required[i], cJSON_CreateNull());
        check_request(root, "invalidArgument", i != 2U, 1U);
    }
    for (size_t i = 0U; i < 4U; i++) {
        root = base_request();
        cJSON_DeleteItemFromObjectCaseSensitive(cJSON_GetObjectItemCaseSensitive(root, "power"), power_keys[i]);
        check_request(root, "invalidArgument", 1, 1U);
        root = base_request();
        cJSON *power = cJSON_GetObjectItemCaseSensitive(root, "power");
        CHECK(cJSON_AddItemToObject(power, power_keys[i], cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(power, power_keys[i]), 1)));
        check_request(root, "invalidArgument", 1, 1U);
    }
    const double invalid_index[] = {-1.0, 1.5, 4294967296.0};
    for (size_t i = 0U; i < 3U; i++) {
        root = base_request(); replace(root, "algorithmIndex", cJSON_CreateNumber(invalid_index[i]));
        check_request(root, "invalidArgument", 0, 0U);
    }
    root = base_request(); replace(root, "algorithmIndex", cJSON_CreateBool(1));
    check_request(root, "invalidArgument", 0, 0U);
    root = base_request(); replace(root, "reboot", cJSON_CreateNumber(1));
    check_request(root, "invalidArgument", 1, 1U);
    root = base_request(); CHECK(cJSON_AddNumberToObject(root, "extra", 1));
    check_request(root, NULL, 1, 1U);
    root = base_request(); CHECK(cJSON_AddNumberToObject(cJSON_GetObjectItemCaseSensitive(root, "power"), "extra", 1));
    check_request(root, NULL, 1, 1U);
    for (size_t i = 0U; i < 2U; i++) {
        root = base_request(); replace(root, i == 0U ? "algorithmType" : "bootMode", cJSON_CreateString("UNKNOWN"));
        check_request(root, "invalidArgument", 1, 1U);
    }
    root = base_request(); replace(cJSON_GetObjectItemCaseSensitive(root, "power"), "memoryType", cJSON_CreateString("LPDDR5"));
    check_request(root, "invalidArgument", 1, 1U);
    const char *const invalid_mv[] = {"", " ", " 1800", "1800 ", "+1800", "-1800", "1800.0",
        "1.8e3", "0x708", "1800mV", "1800x", "0", "65536", "999999999999999999999999",
        "1801", "1799", "790", "3360", "１８００"};
    for (size_t i = 0U; i < sizeof(invalid_mv) / sizeof(invalid_mv[0]); i++) {
        root = base_request(); replace(cJSON_GetObjectItemCaseSensitive(root, "power"), "vdd1", cJSON_CreateString(invalid_mv[i]));
        check_request(root, "invalidArgument", 1, 1U);
    }
    root = base_request(); replace(cJSON_GetObjectItemCaseSensitive(root, "power"), "vdd1", cJSON_CreateNumber(1800));
    check_request(root, "invalidArgument", 1, 1U);
    root = base_request(); replace(cJSON_GetObjectItemCaseSensitive(root, "power"), "vddq", cJSON_CreateBool(1));
    check_request(root, "invalidArgument", 1, 1U);
    root = base_request(); replace(cJSON_GetObjectItemCaseSensitive(root, "power"), "vddq", cJSON_CreateString("1680"));
    check_request(root, "invalidArgument", 1, 1U);
    root = base_request(); replace(cJSON_GetObjectItemCaseSensitive(root, "power"), "vdd2", cJSON_CreateString("1680"));
    check_request(root, "invalidArgument", 1, 1U);
    root = base_request(); replace(cJSON_GetObjectItemCaseSensitive(root, "power"), "vdd1", cJSON_CreateString("3350"));
    CHECK(pc_test_start_parse(root, &view) == PC_TEST_JSON_OK && view.target_mv[0] == 3350U);
    check_request(root, NULL, 1, 1U); /* 可写但极端值也不执行，不能当成安全批准。 */
    root = base_request(); replace(cJSON_GetObjectItemCaseSensitive(root, "power"), "vdd1", cJSON_CreateString("01800"));
    CHECK(pc_test_start_parse(root, &view) == PC_TEST_JSON_OK && view.target_mv[0] == 1800U);
    cJSON_Delete(root);
    /* 旧键和新旧混用均拒绝，不能把电压误当档位；错误仍关联原algorithmIndex。 */
    const char *const old_keys[] = {"vdd1Steps", "vdd2Steps", "vddqSteps"};
    for (unsigned i = 0U; i < 3U; ++i) {
        root = base_request(); cJSON *power = cJSON_GetObjectItemCaseSensitive(root, "power");
        cJSON_DeleteItemFromObjectCaseSensitive(power, power_keys[i + 1U]);
        CHECK(cJSON_AddNumberToObject(power, old_keys[i], 0));
        check_request(root, "invalidArgument", 1, 1U);
    }

    /* 直接构造非有限cJSON值，证明浮点转整数前已拒绝；失败不改变输出视图。 */
    for (size_t i = 0U; i < 2U; i++) {
        root = base_request();
        cJSON *number = cJSON_GetObjectItemCaseSensitive(root, "algorithmIndex");
        number->valuedouble = i == 0U ? NAN : INFINITY;
        uint32_t index = 123U;
        CHECK(pc_test_start_read_index(root, &index) != PC_TEST_JSON_OK && index == 123U);
        memset(&view, 0xA5, sizeof(view));
        pc_test_start_view_t before = view;
        CHECK(pc_test_start_parse(root, &view) != PC_TEST_JSON_OK && memcmp(&view, &before, sizeof(view)) == 0);
        cJSON_Delete(root);
        root = base_request();
        replace(cJSON_GetObjectItemCaseSensitive(root, "power"), "vdd2", cJSON_CreateNumber(1100));
        number = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root, "power"), "vdd2");
        number->valuedouble = i == 0U ? NAN : INFINITY;
        CHECK(pc_test_start_parse(root, &view) != PC_TEST_JSON_OK);
        cJSON_Delete(root);
    }
    maintenance_active = 1;
    check_request(base_request(), "busy", 1, 1U);
    root = base_request(); cJSON_DeleteItemFromObjectCaseSensitive(root, "power");
    check_request(root, "busy", 1, 1U);
    maintenance_active = 0;
    /* 0601复用真实分发和JSON组包，证明20mΩ/10mΩ系数进入线上电流/功率。 */
    CHECK(PAC1934_RSENSE_B1_UOHM == PC_TEST_EXPECTED_RSENSE);
    query_monitor = 1;
    pc_protocol_frame_t query = {
        .command_id = PC_COMMAND_QUERY_POWER_MONITOR, .service_id = 0U,
        .sequence = 888U, .json = (const uint8_t *)"{}", .json_length = 2U
    };
    pc_dispatch_response_t response;
    CHECK(pc_dispatch_handle(&query, 18U, &response) == PC_DISPATCH_RESPONSE_READY);
    CHECK(response.data[10] == 6U && response.data[11] == 2U && response.data[15] == 18U);
    cJSON *body = NULL;
    CHECK(pc_json_parse_object(response.data + 18U, response.length - 18U, &body, NULL) == PC_JSON_OK);
    CHECK(cJSON_GetObjectItemCaseSensitive(body, "sampleAgeMs")->valueint == 50);
    CHECK(cJSON_GetObjectItemCaseSensitive(body, "validMask")->valueint == 3);
    CHECK(strcmp(cJSON_GetObjectItemCaseSensitive(body, "samplePowerState")->valuestring, "on") == 0);
    const int32_t expected_mv[] = {1800, 1100, 600};
    for (int rail = 0; rail < 3; rail++) {
        CHECK(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(body, "voltageMv"), rail)->valueint == expected_mv[rail]);
        CHECK(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(body, "currentMa"), rail)->valueint ==
              (PC_TEST_EXPECTED_RSENSE == 20000U ? 2500 : 5000));
        CHECK(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(body, "powerMw"), rail)->valueint ==
              (PC_TEST_EXPECTED_RSENSE == 20000U ? 80000 : 160000));
    }
    cJSON_Delete(body);
    message("PASS: actual START_TEST parser/dispatch, index, maintenance admission and service handoff\n");
    message("PASS: actual PAC conversion with board shunt reaches 0602 JSON\n");
    finish(0U);
}
