#include "support/qemu_assert.h"
#include "../App/tasks/rk/rk_task.c"
#include "../App/tasks/rk/rk_link.c"

/* Drive one worker iteration at a time, using the real RK request and result codecs. */
#define FIXTURE_REQUEST_QUEUE ((QueueHandle_t)1)
#define FIXTURE_RESPONSE_QUEUE ((QueueHandle_t)2)

QueueHandle_t xQueueGenericCreate(UBaseType_t count, UBaseType_t size, uint8_t type)
{
    if (count != 8U || type != queueQUEUE_TYPE_BASE) return NULL;
    if (size == sizeof(rk_request_t)) return FIXTURE_REQUEST_QUEUE;
    return size == sizeof(rk_response_t) ? FIXTURE_RESPONSE_QUEUE : NULL;
}

static TickType_t now;
static rk_request_t queued;
static rk_response_t delivered[4];
static unsigned event_count, wire_count;
static const uint64_t first_tx = UINT64_MAX - 3U;
static int queue_full;
static tlv_frame_t last_frame;
void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}
TickType_t xTaskGetTickCount(void)
{
    return now;
}
pwr_ctrl_state_t pwr_ctrl_get_state(void)
{
    return PWR_CTRL_STATE_ON;
}
BaseType_t xQueueGenericSend(QueueHandle_t q, const void *item, TickType_t wait, BaseType_t pos)
{
    EXPECT(!wait && pos == queueSEND_TO_BACK);
    if (q == FIXTURE_REQUEST_QUEUE) {
        EXPECT(!queued.command_id);
        queued = *(const rk_request_t *)item;
    } else {
        EXPECT(q == FIXTURE_RESPONSE_QUEUE);
        if (queue_full) return pdFALSE;
        EXPECT(event_count < 4U);
        delivered[event_count++] = *(const rk_response_t *)item;
    }
    return pdTRUE;
}
BaseType_t xQueueReceive(QueueHandle_t q, void *out, TickType_t wait)
{
    EXPECT(q == FIXTURE_REQUEST_QUEUE && !wait);
    if (!queued.command_id) return pdFALSE;
    *(rk_request_t *)out = queued;
    queued.command_id = 0;
    return pdTRUE;
}
int uart_send(int id, uint8_t *wire, uint16_t length)
{
    EXPECT(id == 0 && tlv_unpack(wire, length, &last_frame) >= 0);
    EXPECT(last_frame.sequence == first_tx + wire_count++);
    return 0;
}
int rk_timing_manual_write_poll(void)
{
    return 0;
}
int rk_timing_readback_poll(rk_readback_source_t source)
{
    (void)source;
    return 0;
}
int rk_timing_readback_receive(const tlv_frame_t *f)
{
    (void)f;
    return 0;
}
void rk_timing_readback_note_write(void) {}
void rk_timing_readback_note_queued(uint64_t seq)
{
    (void)seq;
}
void rk_timing_readback_heartbeat_tx(uint64_t seq)
{
    (void)seq;
}
void rk_timing_readback_heartbeat_rx(uint64_t seq)
{
    (void)seq;
}
int rk_idd_start(uint16_t cmd, uint64_t seq)
{
    (void)cmd;
    (void)seq;
    EXPECT(0);
    return -1;
}
int rk_idd_process(rk_response_t *response)
{
    (void)response;
    EXPECT(0);
    return 0;
}
void rk_idd_cancel(void)
{
    EXPECT(0);
}
void rk_trace_received(const tlv_frame_t *f)
{
    (void)f;
}
void rk_trace_query_while_busy(const tlv_frame_t *f)
{
    (void)f;
}
void rk_trace_ready(uint64_t seq, int queried)
{
    (void)seq;
    (void)queried;
}
void rk_trace_rejected(rk_rx_reject_reason_t reason, const tlv_frame_t *f)
{
    (void)reason;
    (void)f;
}
void rk_trace_progress(const tlv_frame_t *f, int valid, unsigned percent)
{
    (void)f;
    (void)valid;
    (void)percent;
}
void rk_trace_sent(uint16_t cmd, const uint8_t *wire, int len, int queued_ok)
{
    (void)cmd;
    (void)wire;
    (void)len;
    EXPECT(queued_ok);
}
void trace_count(trace_group_t group, trace_direction_t direction)
{
    (void)group;
    (void)direction;
}

void test_main(void)
{
    EXPECT(rk_link_prepare());
    /* Start near wrap so real transmissions exercise both sides of the reply window. */
    s_next_sequence = first_tx;
    EXPECT(rk_link_ready_begin(42) == 0);
    tlv_frame_t query = {.count = 1,
                         .payload_used = 2,
                         .units = {{TLV_TYPE_CMD, 0, 2}},
                         .payload = {RK_CMD_QUERY_FREQUENCY, 0},
                         .sequence = 192};
    rk_task_handoff_receive(&query);
    EXPECT(wire_count == 1 && last_frame.count == 2 && last_frame.payload[0] == RK_CMD_QUERY_FREQUENCY);
    now = pdMS_TO_TICKS(1000);
    rk_task_handoff_heartbeat();
    EXPECT(wire_count == 2 && !last_frame.count);
    rk_request_t request = {.command_id = 0x91, .cookie = 11, .timeout_ms = 20};
    request.parameter_value = 1;
    EXPECT(rk_link_request(&request) == -1 && !queued.command_id);
    queued = request; /* A stale/invalid queue producer must fail before UART access. */
    process_request();
    process_request();
    EXPECT(event_count == 1 && delivered[0].status == RK_RESPONSE_INVALID && wire_count == 2);
    request.parameter_value = 0;
    EXPECT(!rk_link_request(&request));
    process_request();
    EXPECT(wire_count == 3 && last_frame.payload[0] == request.command_id);
    uint64_t first_sequence = last_frame.sequence;
    ++request.cookie;
    request.timeout_ms = 0; /* Keep the second command pending through the next periodic heartbeat. */
    EXPECT(!rk_link_request(&request));
    now += pdMS_TO_TICKS(21);
    queue_full = 1;
    process_request();
    tlv_frame_t result = {
        .count = 3,
        .payload_used = 11,
        .payload = {0x91, 0},
        .units = {{TLV_TYPE_RESULT_CMD, 0, 2}, {TLV_TYPE_RESULT_FAIL, 2, 1}, {TLV_TYPE_RESULT_TIME, 3, 8}}};
    result.sequence = first_sequence + 1U;
    rk_task_handoff_receive(&result);
    process_request();
    EXPECT(wire_count == 3 && event_count == 1);
    result.sequence = first_sequence;
    rk_task_handoff_receive(&result);
    process_request();
    EXPECT(event_count == 1 && wire_count == 3);
    queue_full = 0;
    process_request();
    EXPECT(event_count == 3 && delivered[1].status == RK_RESPONSE_TIMEOUT);
    EXPECT(delivered[2].status == RK_RESPONSE_RECOVERED && delivered[1].cookie == 11 && delivered[2].cookie == 11);
    EXPECT(wire_count == 4 && delivered[1].sequence == first_sequence && delivered[2].sequence == first_sequence);
    rk_task_handoff_receive(&result); /* old result while the same algorithm runs for cookie 12 */
    process_request();
    EXPECT(event_count == 3 && wire_count == 4);
    EXPECT(last_frame.sequence == UINT64_MAX);
    now += pdMS_TO_TICKS(1000);
    rk_task_handoff_heartbeat();
    EXPECT(wire_count == 5 && last_frame.sequence == 0 && !last_frame.count);

    /* Startup accepts a lagging echo inside the two transmitted heartbeats. */
    tlv_frame_t heartbeat = {.sequence = first_tx};
    rk_task_handoff_receive(&heartbeat);
    heartbeat.sequence = 1;
    rk_task_handoff_receive(&heartbeat);
    EXPECT(rk_link_ready_poll(42) == 0);
    heartbeat.sequence = UINT64_MAX;
    rk_task_handoff_receive(&heartbeat);
    EXPECT(rk_link_ready_poll(42) == 1);

    result.sequence = 1;
    rk_task_handoff_receive(&result);
    process_request();
    EXPECT(event_count == 3);
    result.sequence = last_frame.sequence;
    rk_task_handoff_receive(&result);
    process_request();
    EXPECT(event_count == 4 && delivered[3].status == RK_RESPONSE_COMPLETE && delivered[3].cookie == 12);
    test_message("PASS: RK transaction sequence, late result, queue backpressure and next algorithm\n");
    test_exit(0);
}
