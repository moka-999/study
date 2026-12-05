#include "pc_result_delivery.h"
#include "support/pc_business_fixture.h"
#include "board_rk_config.h"

static void round_end(void)
{
    pc_dispatch_response_t response;
    CHECK(dispatch(PC_COMMAND_ROUND_END, "{\"failChips\":[]}", 83, &response) == PC_DISPATCH_NO_RESPONSE);
    CHECK(stop_requested);
    step_power(0);
    mock_power_state = PWR_CTRL_STATE_OFF;
    stop_ready = 1;
    step_power(10);
    CHECK(pc_dispatch_next_response(83, &response) == PC_DISPATCH_RESPONSE_READY);
    cJSON *body = decode(&response, PC_COMMAND_COMMAND_RESP, 83);
    number_is(body, "requestCommandId", PC_COMMAND_ROUND_END);
    string_is(body, "status", "completed");
    cJSON_Delete(body);
}

static void inject(rk_response_status_t status, uint64_t address)
{
    inject_mask(status, address != 0U, address, 0U);
}

static void pass_result(void)
{
    pc_dispatch_response_t response;
    inject(RK_RESPONSE_COMPLETE, 0);
    CHECK(pc_dispatch_next_response(84, &response) == PC_DISPATCH_RESPONSE_READY);
    cJSON *body = decode(&response, PC_COMMAND_TEST_RESULT_REPORT, 84);
    string_is(body, "algorithmName", "mats");
    string_is(body, "siteId", site_label);
    number_is(body, "algorithmIndex", 37);
    const cJSON *dies = cJSON_GetObjectItemCaseSensitive(body, "testResults");
    CHECK(cJSON_GetArraySize(dies) == 2);
    for (int i = 0; i < 2; ++i) number_is(cJSON_GetArrayItem(dies, i), "testStatus", 1);
    cJSON_Delete(body);
    pc_dispatch_response_sent(response.command_id);
    pc_result_acked();
    CHECK(!pc_result_pending());
}

static void slt_finish_session(void)
{
    CHECK(handoff_test.prepared);
    pc_dispatch_response_t response;
    handoff_test.status = HANDOFF_SLT_RELEASED;
    for (unsigned i = 0; i < 12 && pc_test_service_busy(); ++i) {
        step_power(20);
        CHECK(pc_dispatch_next_response(86, &response) == PC_DISPATCH_NO_RESPONSE);
        if (mock_power_state == PWR_CTRL_STATE_WAIT_SECOND_RAIL_OFF) {
            mock_power_state = PWR_CTRL_STATE_OFF;
            handoff_test.reserved = 0;
            handoff_test.prepared = 0;
            handoff_test.status = HANDOFF_SLT_OFF_READY;
        }
    }
    CHECK(!pc_test_service_busy() && mock_power_state == PWR_CTRL_STATE_OFF);
}
static void confirm_power(void)
{
    static uint64_t seq;
    tlv_frame_t f = {.sequence = ++seq};
    rk_link_ready_note_tx(f.sequence);
    rk_link_ready_note_rx(&f);
    startup_ready = 1;
}

static const char *const switch_timing_names[] = {
    "CASWriteLatency", "CASReadLatency", "tREFI", "tWR", "tRTP", "tRCD", "tRP",
    "tRASmin", "tRASmax", "tWTR", "tRFCmin", "tFAW", "tCCD", "tRRD", "BL"
};

static char *switch_request(uint16_t command, const char *frequency, int external)
{
    cJSON *root = cJSON_Parse(command == PC_COMMAND_SLT_START ? SLT_START :
                             external ? START_JSON : COLD_START);
    CHECK(root);
    if (command == PC_COMMAND_PARA_START) {
        CHECK(cJSON_ReplaceItemInObjectCaseSensitive(root, "algorithmType", cJSON_CreateString("parametric")));
        CHECK(cJSON_ReplaceItemInObjectCaseSensitive(root, "algorithmName", cJSON_CreateString("idd_0")));
    }
    cJSON *timing = cJSON_GetObjectItemCaseSensitive(root, "TimingParameters");
    CHECK(cJSON_AddStringToObject(timing, "Freq", frequency));
    CHECK(cJSON_AddStringToObject(timing, "FutureField", "ignored"));
    for (unsigned i = 0U; i < PC_TIMING_PARAMETER_COUNT; ++i) {
        char value[12];
        snprintf(value, sizeof(value), "%u", i + 1U);
        CHECK(cJSON_AddStringToObject(timing, switch_timing_names[i], value));
    }
    char *json = cJSON_PrintUnformatted(root); CHECK(json);
    cJSON_Delete(root);
    return json;
}

/* 不注入RK频率请求；只推进硬件端口和普通设置的本地SENT事件，检验可选查询不会卡流程。 */
static void switch_execute(uint16_t command, const char *frequency, int external)
{
    pc_dispatch_response_t response;
    char *json = switch_request(command, frequency, external);
    unsigned observed = queue_calls, settings = 0U, algorithms = 0U;
    unsigned previous_on = power_on_calls, previous_arms = readback_arms;
    unsigned previous_done = readback_settings_done;
    unsigned previous_waits = readback_waits;
    trace_capture_begin();
    round_command(command, json, "accepted", NULL);
    CHECK(strstr(trace_capture_text(), "timingEnable=" S(B1_RK_TIMING_ENABLE)
                 " freqEnable=" S(B1_RK_FREQ_ENABLE)));
    trace_capture_stop();
    cJSON_free(json);
    const cJSON *saved = pc_test_service_timing_parameters();
    string_is(saved, "Freq", frequency);
    string_is(saved, "BL", "15");
    CHECK(!cJSON_GetObjectItemCaseSensitive(saved, "FutureField"));
    CHECK(test_execution_kind() == (command == PC_COMMAND_SLT_START    ? TEST_SLT
                                    : command == PC_COMMAND_PARA_START ? TEST_PARA
                                                                       : TEST_FUNC));
    if (!external && (command == PC_COMMAND_SLT_START ||
                      pc_power_service_diagnostic()->phase != PC_POWER_DONE)) {
        uint32_t token;
        CHECK(rk_link_frequency_get(&token) == (B1_RK_FREQ_ENABLE ? strtoll(frequency, NULL, 10) : -1));
        CHECK(token != 0U && rk_link_frequency_status(token) == 0);
    }
    int prepared = external;
    for (unsigned step = 0U; step < 80U; ++step) {
        if (queue_calls != observed) {
            CHECK(queue_calls == observed + 1U);
            observed = queue_calls;
            if (rk_is_timing_command(queued_request.command_id)) {
                /* 每次 SENT 事件都晚于入队；最后一项尚未返回时不能放行回读。 */
                CHECK(readback_settings_done == previous_done);
                CHECK(B1_RK_TIMING_ENABLE && settings < PC_TIMING_PARAMETER_COUNT);
                CHECK(queued_request.command_id == pc_timing_command(settings));
                CHECK(queued_request.parameter_value == settings + 1U);
                ++settings;
                queued_response = (rk_response_t){.cookie = queued_request.cookie, .status = RK_RESPONSE_SENT};
                response_ready = 1;
            } else {
                CHECK(command != PC_COMMAND_SLT_START && algorithms == 0U);
                CHECK(queued_request.command_id == (command == PC_COMMAND_PARA_START ? 21U : TEST_MATS_COMMAND));
                ++algorithms;
            }
        }
        if (prepared && (command == PC_COMMAND_SLT_START || algorithms == 1U)) break;
        if (mock_power_state == PWR_CTRL_STATE_WAIT_FIRST_RAIL) mock_power_state = PWR_CTRL_STATE_ON;
        if (mock_power_state == PWR_CTRL_STATE_WAIT_SECOND_RAIL_OFF) mock_power_state = PWR_CTRL_STATE_OFF;
        /* 让冷启动后的回读跨过一次 PC 轮询；此时不能开始算法或把网络交给 EDK。 */
        readback_held = readback_arms != previous_arms && readback_waits == previous_waits;
        /* SLT关闭普通时序后不需要额外SPL心跳；FUNC/PARA原有ready门禁仍生效。 */
        if (mock_power_state == PWR_CTRL_STATE_ON && (command != PC_COMMAND_SLT_START || B1_RK_TIMING_ENABLE))
            confirm_power();
        step_power(20U);
        if (pc_dispatch_next_response(91U, &response)) {
            CHECK(!readback_held);
            CHECK(!external && !prepared);
            cJSON *body = decode(&response, PC_COMMAND_COMMAND_RESP, 91U);
            number_is(body, "requestCommandId", command);
            string_is(body, "status", "completed");
            CHECK(!cJSON_GetObjectItemCaseSensitive(body, "errorCode"));
            if (command == PC_COMMAND_SLT_START)
                CHECK(cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(body, "algorithmIndex")));
            else number_is(body, "algorithmIndex", 37U);
            cJSON_Delete(body);
            prepared = 1;
        }
        if (readback_held) {
            CHECK(!algorithms && !handoff_test.prepared);
            CHECK(queue_calls == observed || rk_is_timing_command(queued_request.command_id));
        }
    }
    CHECK(prepared && settings == (B1_RK_TIMING_ENABLE ? PC_TIMING_PARAMETER_COUNT : 0U));
    CHECK(readback_arms - previous_arms == power_on_calls - previous_on);
    if (power_on_calls != previous_on) {
        CHECK(readback_deferred == (settings != 0U));
        if (settings) CHECK(readback_settings_done == previous_done + 1U);
        CHECK(readback_waits > previous_waits);
    }
    CHECK(algorithms == (command == PC_COMMAND_SLT_START ? 0U : 1U));
    string_is(pc_test_service_timing_parameters(), "Freq", frequency);
    CHECK(test_execution_phase() == TEST_RUNNING);
    if (command == PC_COMMAND_SLT_START) {
        if (!B1_RK_TIMING_ENABLE) {
            /* 未主动设置时序时，completed之后的DDR查询仍属于本轮配置。 */
            CHECK(rk_link_frequency_get(NULL) == (B1_RK_FREQ_ENABLE ? strtoll(frequency, NULL, 10) : -1));
        }
        slt_finish_session();
    } else {
        inject(RK_RESPONSE_COMPLETE, 0U);
        CHECK(pc_dispatch_next_response(92U, &response) == 1);
        cJSON *body = decode(&response, command == PC_COMMAND_PARA_START ? PC_COMMAND_PARA_RESULT :
                            PC_COMMAND_TEST_RESULT_REPORT, 92U);
        cJSON_Delete(body);
        /* Drain/reconnect models only the TCP task's callbacks. A new PC sequence
         * must carry the identical retained payload without resubmitting the RK job. */
        pc_dispatch_response_t replay;
        unsigned before_reconnect = queue_calls;
        CHECK(pc_result_pending());
        pc_dispatch_response_sent(response.command_id);
        CHECK(pc_dispatch_next_response(93, &replay) == PC_DISPATCH_NO_RESPONSE);
        pc_dispatch_disconnected();
        CHECK(pc_dispatch_next_response(1, &replay) == PC_DISPATCH_RESPONSE_READY);
        cJSON_Delete(decode(&replay, response.command_id, 1));
        CHECK(replay.length == response.length && replay.result_index == response.result_index);
        CHECK(memcmp(replay.data + PC_PROTOCOL_HEADER_SIZE, response.data + PC_PROTOCOL_HEADER_SIZE,
                     response.length - PC_PROTOCOL_HEADER_SIZE) == 0);
        pc_dispatch_response_sent(replay.command_id);
        pc_result_acked();
        CHECK(!pc_result_pending() && queue_calls == before_reconnect);
    }
    CHECK(!pc_test_service_busy());
}

static void *no_memory(size_t bytes)
{
    (void)bytes;
    return NULL;
}

/* Exercise admission, frozen delivery and recovery through the same entry points as TCP. */
static void test_failed_delivery_and_late_rk(void)
{
    pc_dispatch_response_t response;
    const cJSON *previous_timing = pc_test_service_timing_parameters();
    cJSON *root = cJSON_Parse(START_JSON);
    pc_test_start_view_t view;
    CHECK(root && pc_test_start_parse(root, &view) == PC_TEST_JSON_OK);
    unsigned queued = queue_calls, reads = result_snapshot_reads;
    uint32_t cookie = test_execution_cookie();
    pc_json_configure_allocator(no_memory, free);
    CHECK(pc_test_service_start(PC_COMMAND_START_TEST, &view, 31, &response) == PC_DISPATCH_ERROR);
    pc_json_configure_allocator(NULL, NULL);
    CHECK(queue_calls == queued && test_execution_cookie() == cookie);
    CHECK(test_execution_phase() == TEST_IDLE && pc_test_service_timing_parameters() == previous_timing);
    cJSON_Delete(root);

    round_command(PC_COMMAND_START_TEST, START_JSON, "accepted", NULL);
    ++queued;
    CHECK(test_execution_phase() == TEST_RUNNING && queue_calls == queued);
    inject(RK_RESPONSE_COMPLETE, 0);
    pc_json_configure_allocator(no_memory, free);
    CHECK(pc_dispatch_next_response(32, &response) == PC_DISPATCH_NO_RESPONSE);
    pc_json_configure_allocator(NULL, NULL);
    CHECK(test_execution_phase() == TEST_REPORTING && result_snapshot_reads == reads + 1);
    pc_dispatch_disconnected();
    CHECK(pc_dispatch_next_response(1, &response) == PC_DISPATCH_RESPONSE_READY);
    cJSON_Delete(decode(&response, PC_COMMAND_TEST_RESULT_REPORT, 1));
    CHECK(queue_calls == queued && result_snapshot_reads == reads + 1);
    pc_dispatch_response_sent(response.command_id);
    pc_result_acked();

    round_command(PC_COMMAND_START_TEST, START_JSON, "accepted", NULL);
    ++queued;
    CHECK(test_execution_phase() == TEST_RUNNING && queue_calls == queued);
    inject(RK_RESPONSE_TIMEOUT, 0);
    CHECK(pc_dispatch_next_response(2, &response) == PC_DISPATCH_RESPONSE_READY);
    cJSON *failure = decode(&response, PC_COMMAND_COMMAND_RESP, 2);
    string_is(failure, "errorCode", "timeout");
    cJSON_Delete(failure);
    CHECK(test_execution_phase() == TEST_WAIT_RECOVERY);
    round_command(PC_COMMAND_START_TEST, START_JSON, "failed", "busy");
    inject(RK_RESPONSE_COMPLETE, 0); /* A timeout is final; recovery alone can release the cookie. */
    CHECK(pc_dispatch_next_response(3, &response) == PC_DISPATCH_NO_RESPONSE);
    CHECK(test_execution_phase() == TEST_WAIT_RECOVERY);
    inject(RK_RESPONSE_RECOVERED, 0);
    CHECK(pc_dispatch_next_response(3, &response) == PC_DISPATCH_NO_RESPONSE);
    CHECK(test_execution_phase() == TEST_IDLE && queue_calls == queued);

    round_command(PC_COMMAND_START_TEST, START_JSON, "accepted", NULL);
    inject(RK_RESPONSE_COMPLETE, 0);
    --queued_response.cookie; /* Previous operation must not finish the current one. */
    CHECK(pc_dispatch_next_response(4, &response) == PC_DISPATCH_NO_RESPONSE);
    CHECK(test_execution_phase() == TEST_RUNNING);
    pass_result();
}

/* A transition timeout and an RK-ready timeout have the same error token. Only
 * the latter produces failed dies, after the cold boot has been powered off. */
static void test_offline_preparation(void)
{
    pc_dispatch_response_t response;
    enum { RAIL_TIMEOUT, HEARTBEAT_TIMEOUT, PREPARED };
    for (int scenario = RAIL_TIMEOUT; scenario <= PREPARED; ++scenario) {
        configure_power();
        unsigned queued = queue_calls;
        round_command(PC_COMMAND_START_TEST, COLD_START, "accepted", NULL);
        pc_dispatch_disconnected();
        for (unsigned step = 0; step < 24 && test_execution_phase() == TEST_PREPARING; ++step) {
            if (scenario != RAIL_TIMEOUT && mock_power_state == PWR_CTRL_STATE_WAIT_FIRST_RAIL)
                mock_power_state = PWR_CTRL_STATE_ON;
            if (scenario == PREPARED && mock_power_state == PWR_CTRL_STATE_ON) confirm_power();
            if (mock_power_state == PWR_CTRL_STATE_WAIT_SECOND_RAIL_OFF) mock_power_state = PWR_CTRL_STATE_OFF;
            step_power(20);
        }
        CHECK(pc_dispatch_next_response(1, &response) == PC_DISPATCH_RESPONSE_READY);
        if (scenario == HEARTBEAT_TIMEOUT) {
            CHECK(queue_calls == queued && mock_power_state == PWR_CTRL_STATE_OFF);
            cJSON *report = decode(&response, PC_COMMAND_TEST_RESULT_REPORT, 1);
            const cJSON *dies = cJSON_GetObjectItemCaseSensitive(report, "testResults");
            CHECK(cJSON_GetArraySize(dies) == 2);
            for (unsigned i = 0; i < 2; ++i) {
                const cJSON *die = cJSON_GetArrayItem(dies, i);
                number_is(die, "testStatus", 0);
                string_is(cJSON_GetObjectItemCaseSensitive(die, "resultDesc"), "errorType", "DdrTrainingFailed");
            }
            cJSON_Delete(report);
            pc_dispatch_response_sent(response.command_id);
            pc_result_acked();
        } else {
            cJSON *reply = decode(&response, PC_COMMAND_COMMAND_RESP, 1);
            number_is(reply, "requestCommandId", PC_COMMAND_START_TEST);
            number_is(reply, "algorithmIndex", 37);
            if (scenario == RAIL_TIMEOUT) {
                string_is(reply, "status", "failed");
                string_is(reply, "errorCode", "timeout");
                CHECK(queue_calls == queued);
            } else {
                string_is(reply, "status", "completed");
                CHECK(!cJSON_GetObjectItemCaseSensitive(reply, "errorCode") && queue_calls == queued + 1);
                pass_result();
            }
            cJSON_Delete(reply);
        }
        CHECK(test_execution_phase() == TEST_IDLE);
        CHECK(pc_dispatch_next_response(2, &response) == PC_DISPATCH_NO_RESPONSE);
    }
}

/* A disconnected chip report is retried under the new sequence. Once confirmed it
 * stays delivered. 0104 and 0107 can then join one shutdown and receive separate replies. */
static void test_round_reconnect_and_joined_stop(void)
{
    configure_power();
    pc_dispatch_response_t first, replay;
    round_command(PC_COMMAND_ROUND_BEGIN, "{}", "completed", NULL);
    observe_round_chip_info(1024);
    CHECK(pc_dispatch_next_response(2, &first) == PC_DISPATCH_RESPONSE_READY);
    cJSON_Delete(decode(&first, PC_COMMAND_CHIP_INFO, 2));
    pc_dispatch_disconnected();
    CHECK(pc_dispatch_next_response(1, &replay) == PC_DISPATCH_RESPONSE_READY);
    cJSON_Delete(decode(&replay, PC_COMMAND_CHIP_INFO, 1));
    CHECK(first.length == replay.length);
    CHECK(!memcmp(first.data + PC_PROTOCOL_HEADER_SIZE, replay.data + PC_PROTOCOL_HEADER_SIZE,
                  first.length - PC_PROTOCOL_HEADER_SIZE));
    pc_dispatch_response_sent(replay.command_id);
    pc_dispatch_disconnected();
    CHECK(pc_dispatch_next_response(1, &first) == PC_DISPATCH_NO_RESPONSE);

    round_command(PC_COMMAND_START_TEST, COLD_START, "accepted", NULL);
    CHECK(dispatch(PC_COMMAND_STOP_TEST, "{}", 2, &first) == PC_DISPATCH_NO_RESPONSE);
    CHECK(dispatch(PC_COMMAND_ROUND_END, "{\"failChips\":[]}", 3, &first) == PC_DISPATCH_NO_RESPONSE);
    step_power(0);
    stop_ready = 1;
    step_power(10);
    const uint16_t commands[] = {PC_COMMAND_STOP_TEST, PC_COMMAND_ROUND_END};
    for (unsigned i = 0; i < 2; ++i) {
        CHECK(pc_dispatch_next_response(4 + i, &first) == PC_DISPATCH_RESPONSE_READY);
        cJSON *body = decode(&first, PC_COMMAND_COMMAND_RESP, 4 + i);
        number_is(body, "requestCommandId", commands[i]);
        string_is(body, "status", "completed");
        cJSON_Delete(body);
    }
    CHECK(!pc_test_service_busy() && !stop_requested);
    CHECK(pc_dispatch_next_response(6, &first) == PC_DISPATCH_NO_RESPONSE);
}

static void test_stop_during_prepare(void)
{
    pc_dispatch_response_t response;
    configure_power();
    unsigned queued = queue_calls;
    round_command(PC_COMMAND_START_TEST, COLD_START, "accepted", NULL);
    CHECK(test_execution_phase() == TEST_PREPARING);
    CHECK(dispatch(PC_COMMAND_STOP_TEST, "{}", 95, &response) == PC_DISPATCH_NO_RESPONSE);
    CHECK(test_execution_phase() == TEST_STOPPING && !stop_ready);
    step_power(0);
    CHECK(pc_dispatch_next_response(95, &response) == PC_DISPATCH_NO_RESPONSE);
    stop_ready = 1;
    step_power(10);
    CHECK(pc_dispatch_next_response(95, &response) == PC_DISPATCH_RESPONSE_READY);
    cJSON *body = decode(&response, PC_COMMAND_COMMAND_RESP, 95);
    number_is(body, "requestCommandId", PC_COMMAND_STOP_TEST);
    string_is(body, "status", "completed");
    cJSON_Delete(body);
    CHECK(test_execution_phase() == TEST_IDLE && test_execution_kind() == TEST_NONE);
    CHECK(queue_calls == queued && !stop_requested);
}

static void test_shmoo_rk_failure(void)
{
    const char *json = "{\"algorithmType\":\"functional\",\"algorithmName\":\"mats\",\"shmoo\":{"
                       "\"x\":{\"type\":\"vdd1\",\"min\":1800,\"max\":1800,\"step\":10},"
                       "\"y\":{\"type\":\"Freq\",\"min\":-1,\"max\":-1}}}";
    configure_power();
    unsigned before = queue_calls;
    round_command(PC_COMMAND_SHMOO_START, json, "accepted", NULL);
    pc_dispatch_response_t response;
    for (unsigned step = 0; step < 20U && queue_calls == before; ++step) {
        if (mock_power_state == PWR_CTRL_STATE_WAIT_FIRST_RAIL) mock_power_state = PWR_CTRL_STATE_ON;
        if (mock_power_state == PWR_CTRL_STATE_ON) confirm_power();
        step_power(20U);
        CHECK(pc_dispatch_next_response(92U, &response) == PC_DISPATCH_NO_RESPONSE);
    }
    CHECK(queue_calls == before + 1U && queued_request.command_id == TEST_MATS_COMMAND);
    inject_mask(RK_RESPONSE_TX_FAILED, 0U, 0U, 0U);
    CHECK(pc_dispatch_next_response(93U, &response) == PC_DISPATCH_RESPONSE_READY);
    cJSON *body = decode(&response, PC_COMMAND_COMMAND_RESP, 93U);
    number_is(body, "requestCommandId", PC_COMMAND_SHMOO_START);
    string_is(body, "status", "failed");
    string_is(body, "errorCode", "txFailed");
    CHECK(!cJSON_GetObjectItemCaseSensitive(body, "algorithmIndex"));
    cJSON_Delete(body);
}

static void check_scan_backpressure(void)
{
    const char *json = "{\"algorithmType\":\"functional\",\"algorithmName\":\"mats\",\"shmoo\":{"
                       "\"x\":{\"type\":\"vdd1\",\"min\":1800,\"max\":1810,\"step\":10},"
                       "\"y\":{\"type\":\"Freq\",\"min\":-1,\"max\":-1}}}";
    configure_power();
    unsigned first_queue = queue_calls;
    round_command(PC_COMMAND_SHMOO_START, json, "accepted", NULL);
    pc_dispatch_response_t response;
    for (unsigned point = 0; point < 2; ++point) {
        unsigned expected = first_queue + point + 1;
        for (unsigned i = 0; i < 30 && queue_calls < expected; ++i) {
            if (mock_power_state == PWR_CTRL_STATE_WAIT_SECOND_RAIL_OFF) mock_power_state = PWR_CTRL_STATE_OFF;
            if (mock_power_state == PWR_CTRL_STATE_WAIT_FIRST_RAIL) mock_power_state = PWR_CTRL_STATE_ON;
            if (mock_power_state == PWR_CTRL_STATE_ON) confirm_power();
            step_power(20);
            CHECK(pc_dispatch_next_response(32, &response) == PC_DISPATCH_NO_RESPONSE);
        }
        CHECK(queue_calls == expected && test_execution_kind() == TEST_SHMOO);
        inject(RK_RESPONSE_COMPLETE, 0);
        pc_json_configure_allocator(no_memory, free);
        CHECK(pc_dispatch_next_response(32, &response) == PC_DISPATCH_NO_RESPONSE);
        pc_json_configure_allocator(NULL, NULL);
        int ready = 0;
        for (unsigned i = 0; i < 12 && !ready; ++i) {
            if (mock_power_state == PWR_CTRL_STATE_WAIT_SECOND_RAIL_OFF) mock_power_state = PWR_CTRL_STATE_OFF;
            step_power(20);
            ready = pc_dispatch_next_response(32, &response);
        }
        CHECK(ready == PC_DISPATCH_RESPONSE_READY && queue_calls == expected);
        cJSON *body = decode(&response, PC_COMMAND_SHMOO_RESULT, 32);
        string_is(body, "shmooprogress", point == 0 ? "running" : "completed");
        const cJSON *dies = cJSON_GetObjectItemCaseSensitive(body, "testResults");
        for (unsigned die = 0; die < 2; ++die) {
            const cJSON *entry = cJSON_GetArrayItem(dies, die);
            number_is(cJSON_GetObjectItemCaseSensitive(entry, "shmoopoint"), "x", 1800 + point * 10);
        }
        cJSON_Delete(body);
        for (unsigned poll = 0; poll < 3; ++poll) {
            step_power(10);
            CHECK(pc_dispatch_next_response(33, &response) == PC_DISPATCH_NO_RESPONSE);
            CHECK(queue_calls == expected && test_execution_phase() == TEST_REPORTING);
        }
        pc_dispatch_response_sent(PC_COMMAND_SHMOO_RESULT);
    }
    CHECK(test_execution_phase() == TEST_IDLE && mock_power_state == PWR_CTRL_STATE_OFF);
}

static void console_debug(const char *line, const char *expected)
{
    console_debug_line = line;
    console_debug_reply[0] = '\0';
    step_power(0U);
    CHECK(!console_debug_line && strstr(console_debug_reply, expected));
}

static void test_console_commands(void)
{
    console_debug("test status", "[test] round=idle phase=idle");
    console_debug("set tWR 1.5", "invalidArgument");
    console_debug("set Unknown 1", "invalidTiming");
    console_debug("set Freq -1", "next manual start");
    CHECK(console_timing_writes == 0U);
    handoff_test.reserved = 1U;
    console_debug("set tWR 123", "busy");
    CHECK(console_timing_writes == 0U);
    handoff_test.reserved = 0U;
    console_debug("set tWR 123", "queued");
    CHECK(console_timing_writes == 1U && console_timing_command == 0x29U && console_timing_value == 123U);
}

void test_main(void)
{
    CHECK(rk_link_prepare());
    power_fixture = 1;
    test_console_commands();
    round_begin();
    const uint16_t commands[] = {PC_COMMAND_START_TEST, PC_COMMAND_PARA_START, PC_COMMAND_SLT_START};
    for (unsigned i = 0U; i < sizeof(commands) / sizeof(commands[0]); ++i) {
        configure_power();
        switch_execute(commands[i], "2133", 0);
    }
    configure_power();
    switch_execute(PC_COMMAND_START_TEST, "2133", 0);
    unsigned on = power_on_calls, off = power_off_calls;
    switch_execute(PC_COMMAND_START_TEST, "2133", 0);
    CHECK(power_on_calls == on && power_off_calls == off);
    switch_execute(PC_COMMAND_START_TEST, "1600", 0);
    CHECK(power_on_calls == on + B1_RK_FREQ_ENABLE);
    CHECK(power_off_calls == off + B1_RK_FREQ_ENABLE);
    configure_power();
    switch_execute(PC_COMMAND_START_TEST, "-123", 0);

    /* 外部已上电的首项可能正赶上启动回读。立即受理，释放后只投递一次。 */
    unsigned previous_queue = queue_calls, previous_arms = readback_arms;
    readback_held = 1;
    round_command(PC_COMMAND_START_TEST, START_JSON, "accepted", NULL);
    pc_dispatch_response_t response;
    CHECK(pc_dispatch_next_response(92U, &response) == 0 && queue_calls == previous_queue);
    readback_held = 0;
    CHECK(pc_dispatch_next_response(92U, &response) == 0 && queue_calls == previous_queue + 1U);
    CHECK(readback_arms == previous_arms && queued_request.command_id == TEST_MATS_COMMAND);
    pass_result();

    char *external = switch_request(PC_COMMAND_START_TEST, "2133", 1);
    if (B1_RK_FREQ_ENABLE) {
        unsigned before = queue_calls;
        round_command(PC_COMMAND_START_TEST, external, "failed", "invalidState");
        CHECK(queue_calls == before);
    } else {
        switch_execute(PC_COMMAND_START_TEST, "2133", 1);
        switch_execute(PC_COMMAND_PARA_START, "2133", 1);
    }
    cJSON *bad = cJSON_Parse(external); CHECK(bad); cJSON_free(external);
    CHECK(cJSON_ReplaceItemInObjectCaseSensitive(cJSON_GetObjectItemCaseSensitive(bad, "TimingParameters"),
                                                "tWR", cJSON_CreateString("invalid")));
    char *bad_json = cJSON_PrintUnformatted(bad); CHECK(bad_json); cJSON_Delete(bad);
    unsigned before = queue_calls;
    round_command(PC_COMMAND_START_TEST, bad_json, "failed", "invalidArgument");
    cJSON_free(bad_json);
    CHECK(queue_calls == before && !pc_test_service_busy());
    test_failed_delivery_and_late_rk();
    test_offline_preparation();
    round_end();
    round_begin();
    test_stop_during_prepare();
    round_command(PC_COMMAND_ROUND_END, "{\"failChips\":[]}", "completed", NULL);
    test_round_reconnect_and_joined_stop();
    test_shmoo_rk_failure();
    check_scan_backpressure();
    message("PASS: PC RK service timing switches, FUNC/PARA/SLT, 15 settings, default frequency, cold reuse and validation\n");
    finish(0U);
}
