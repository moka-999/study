/* Translate validated PC fields and encode synchronous executor events at the PC boundary. */
#include "pc_test_service.h"
#include "test_execution.h"
#include "pc_command_response.h"
#include "pc_shmoo.h"
#include "pc_trace.h"
#include <string.h>

typedef struct {
    uint32_t sequence;
    pc_dispatch_response_t *wire;
    const pc_test_start_view_t *start;
    cJSON *candidate_timing;
    bool accepted;
} adapter_t;

_Static_assert((int)TEST_OUTPUT_ERROR == (int)PC_DISPATCH_ERROR &&
                   (int)TEST_NO_OUTPUT == (int)PC_DISPATCH_NO_RESPONSE &&
                   (int)TEST_OUTPUT_READY == (int)PC_DISPATCH_RESPONSE_READY,
               "adapter result mapping");

static cJSON *last_timing;

const cJSON *pc_test_service_timing_parameters(void)
{
    return last_timing;
}

static cJSON *copy_timing_parameters(const cJSON *timing)
{
    cJSON *copy = cJSON_CreateObject();
    if (!copy) return NULL;
    for (const cJSON *item = timing->child; item; item = item->next) {
        if (pc_timing_field_index(item->string) < 0) continue;
        if (!cJSON_AddStringToObject(copy, item->string, item->valuestring)) {
            cJSON_Delete(copy);
            return NULL;
        }
    }
    return copy;
}

static test_output_t command_event(void *context, uint16_t command, test_status_t status, business_error_t error,
                                   const uint32_t *index)
{
    adapter_t *adapter = context;
    static const char *const status_names[] = {
        [TEST_ACCEPTED] = "accepted", [TEST_COMPLETED] = "completed", [TEST_FAILED] = "failed"};
    int result = pc_command_reply(command, adapter->sequence, status_names[status], business_error_name(error), index,
                                  adapter->wire);
    /* The executor emits accepted before queue/power side effects. Keep this copy provisional
     * until the whole submission succeeds. A later failure replaces the provisional 0006. */
    adapter->accepted = result == PC_DISPATCH_RESPONSE_READY && status == TEST_ACCEPTED;
    if (adapter->accepted && adapter->start && adapter->start->timing_parameters) {
        adapter->candidate_timing = copy_timing_parameters(adapter->start->timing_parameters);
        if (!adapter->candidate_timing) return TEST_OUTPUT_ERROR;
    }
    return (test_output_t)result;
}

/* Takes ownership of the JSON tree, including on error. */
static test_output_t pack(adapter_t *adapter, uint16_t command, uint32_t index, cJSON *body)
{
    char json[PC_DISPATCH_RESPONSE_CAPACITY - PC_PROTOCOL_HEADER_SIZE];
    int encoded = body && cJSON_PrintPreallocated(body, json, sizeof(json), 0);
    cJSON_Delete(body);
    if (!encoded) return TEST_OUTPUT_ERROR;
    pc_dispatch_response_t *wire = adapter->wire;
    wire->command_id = command;
    wire->result_index = index;
    return pc_protocol_build_response(command, adapter->sequence, (const uint8_t *)json, (uint32_t)strlen(json),
                                      wire->data, sizeof(wire->data), &wire->length) == 0
               ? TEST_OUTPUT_READY
               : TEST_OUTPUT_ERROR;
}

static test_output_t chip_event(void *context, const rk_ddr_chip_t chips[RK_DDR_MIRROR_COUNT])
{
    cJSON *body = cJSON_CreateObject();
    cJSON *array = body ? cJSON_AddArrayToObject(body, "chipinfo") : NULL;
    for (unsigned i = 0; i < RK_DDR_MIRROR_COUNT; ++i) {
        if (!array || !pc_chip_info_append(array, i, chips[i].memory_type, chips[i].size_mib)) {
            cJSON_Delete(body);
            return TEST_OUTPUT_ERROR;
        }
    }
    return pack(context, PC_COMMAND_CHIP_INFO, 0, body);
}

static test_output_t point_event(void *context, const pc_shmoo_plan_t *plan, uint8_t failed_mask)
{
    return pack(context, PC_COMMAND_SHMOO_RESULT, 0, pc_shmoo_result_create(plan, failed_mask));
}

static test_output_t algorithm_event(void *context, uint16_t command, const test_algorithm_result_t *r)
{
    cJSON *body;
    if (r->training_failed) {
        body = pc_ddr_training_failed_result_create(r->category, r->name, r->index, r->site_id, r->elapsed_ms);
    } else {
        body = pc_algorithm_result_create(r->category, r->name, r->index, r->site_id, r->elapsed_ms, r->dies);
        if (body && !pc_test_add_measurement(body, r->measurement)) {
            cJSON_Delete(body);
            return TEST_OUTPUT_ERROR;
        }
    }
    return pack(context, command, r->index, body);
}

static test_sink_t output(adapter_t *adapter)
{
    return (test_sink_t){adapter, command_event, chip_event, point_event, algorithm_event};
}

static pc_dispatch_result_t submit(uint16_t command, const pc_test_start_view_t *view, uint32_t sequence,
                                   pc_dispatch_response_t *wire)
{
    if (!view || !wire) return PC_DISPATCH_ERROR;
    adapter_t adapter = {.sequence = sequence, .wire = wire, .start = view};
    test_sink_t sink = output(&adapter);
    test_start_request_t request = {.name = view->algorithm_name,
                                    .index = view->algorithm_index,
                                    .timing = view->timing,
                                    .external_ready = view->external_ready,
                                    .timeout_ms = view->timeout_ms,
                                    .reboot = view->reboot};
    if (!strcmp(view->algorithm_type, "functional")) request.kind = TEST_FUNC;
    else if (!strcmp(view->algorithm_type, "parametric")) request.kind = TEST_PARA;
    else if (!strcmp(view->algorithm_type, "slt")) request.kind = TEST_SLT;
    if (!view->external_ready) {
        request.power.memory_type = !strcmp(view->memory_type, "LPDDR4") ? DDR_MEMORY_LPDDR4 : DDR_MEMORY_LPDDR4X;
        if (pc_boot_mode_parse(view->boot_mode, &request.power.boot_mode) != 0)
            return pc_command_reply(command, sequence, "failed", "invalidArgument",
                                    command == PC_COMMAND_SLT_START ? NULL : &request.index, wire);
        memcpy(request.power.mv, view->target_mv, sizeof(request.power.mv));
    }
    test_output_t result =
        command == PC_COMMAND_SLT_START ? test_slt_start(&request, &sink) : test_start(command, &request, &sink);
    if (result == TEST_OUTPUT_READY && adapter.accepted) {
        cJSON_Delete(last_timing);
        last_timing = adapter.candidate_timing;
        pc_trace_start(command, view, view->algorithm_name, test_execution_cookie());
    } else cJSON_Delete(adapter.candidate_timing);
    return (pc_dispatch_result_t)result;
}

pc_dispatch_result_t pc_test_service_start(uint16_t command, const pc_test_start_view_t *view, uint32_t sequence,
                                           pc_dispatch_response_t *wire)
{
    if (command != PC_COMMAND_START_TEST && command != PC_COMMAND_PARA_START) return PC_DISPATCH_ERROR;
    return submit(command, view, sequence, wire);
}

pc_dispatch_result_t pc_test_slt_start(const pc_test_start_view_t *view, uint32_t sequence,
                                       pc_dispatch_response_t *wire)
{
    return submit(PC_COMMAND_SLT_START, view, sequence, wire);
}

pc_dispatch_result_t pc_test_shmoo_start(const cJSON *root, uint32_t sequence, pc_dispatch_response_t *wire)
{
    if (!root || !wire) return PC_DISPATCH_ERROR;
    adapter_t adapter = {.sequence = sequence, .wire = wire};
    test_sink_t sink = output(&adapter);
    pc_shmoo_plan_t plan;
    business_error_t error = pc_shmoo_parse(root, &plan);
    return (pc_dispatch_result_t)test_shmoo_start(&plan, error, &sink);
}

pc_dispatch_result_t pc_test_round_begin(uint32_t sequence, pc_dispatch_response_t *wire)
{
    adapter_t adapter = {.sequence = sequence, .wire = wire};
    test_sink_t sink = output(&adapter);
    return (pc_dispatch_result_t)test_round_begin(wire ? &sink : NULL);
}

pc_dispatch_result_t pc_test_round_end(uint32_t mask, uint32_t sequence, pc_dispatch_response_t *wire)
{
    adapter_t adapter = {.sequence = sequence, .wire = wire};
    test_sink_t sink = output(&adapter);
    return (pc_dispatch_result_t)test_round_end(mask, wire ? &sink : NULL);
}

int pc_test_service_poll(uint32_t sequence, pc_dispatch_response_t *wire)
{
    adapter_t adapter = {.sequence = sequence, .wire = wire};
    test_sink_t sink = output(&adapter);
    return test_poll(wire ? &sink : NULL);
}
