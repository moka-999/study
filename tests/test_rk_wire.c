/* Golden B1/RK UART frames from the wire specification. Header/body CRCs were
 * calculated independently using reflected polynomial 0xa001 and seed 0xffff. */
#include "support/qemu_assert.h"
#include "frame.h"
#include "state_machine.h"
#include "FreeRTOS.h"
#include "task.h"
#include <string.h>

static const uint64_t sequence = UINT64_C(0x0102030405060708);
static TickType_t tick;
TickType_t xTaskGetTickCount(void)
{
    return tick;
}

static const uint8_t heartbeat[] = {
    0x5a, 0x00, 0x00, 0x51, 0xd3, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0xb0, 0xcf, 0xa5,
};
static const uint8_t legacy_heartbeat[] = {
    0x5a, 0x00, 0x04, 0x50, 0x10, 0x01, 0x02, 0x03, 0x04, 0x05,
    0x06, 0x07, 0x08, 0x00, 0x00, 0x00, 0x00, 0x16, 0xff, 0xa5,
};
static const uint8_t command[] = {
    0x5a, 0x00, 0x08, 0x50, 0x15, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
    0x08, 0x50, 0x00, 0x00, 0x04, 0x91, 0x00, 0x5a, 0xa5, 0x16, 0xa3, 0xa5,
};
static const uint8_t idd_enter[] = {
    0x5a, 0x00, 0x0b, 0x10, 0x14, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x50,
    0x00, 0x00, 0x02, 0x15, 0x00, 0x10, 0x1a, 0x00, 0x01, 0x01, 0xa1, 0x5c, 0xa5,
};
static const uint8_t timing[] = {
    0x5a, 0x00, 0x0e, 0xd0, 0x17, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x50, 0x00,
    0x00, 0x02, 0x25, 0x00, 0x70, 0x1b, 0x00, 0x04, 0x78, 0x56, 0x34, 0x12, 0xdd, 0x74, 0xa5,
};
static const uint8_t timing_query[] = {
    0x5a, 0x00, 0x0b, 0x10, 0x14, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x50,
    0x00, 0x00, 0x02, 0x43, 0x00, 0x30, 0x21, 0x00, 0x01, 0x03, 0x9a, 0x7b, 0xa5,
};
static const uint8_t frequency[] = {
    0x5a, 0x00, 0x12, 0xd1, 0xde, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x50, 0x01, 0x00, 0x02,
    0x35, 0x00, 0x80, 0x1c, 0x00, 0x08, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x33, 0x73, 0xa5,
};
static const uint8_t extension[] = {
    0x5a, 0x00, 0x06, 0xd1, 0xd1, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06,
    0x07, 0x08, 0xfa, 0xaa, 0x00, 0x02, 0x5a, 0xa5, 0x19, 0x79, 0xa5,
};
static const uint8_t progress[] = {
    0x5a, 0x00, 0x0b, 0x10, 0x14, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x30,
    0x16, 0x00, 0x01, 0x64, 0x50, 0x01, 0x00, 0x02, 0x91, 0x00, 0x64, 0x8e, 0xa5,
};
static const uint8_t pass[] = {
    0x5a, 0x00, 0x17, 0x11, 0xdd, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
    0x50, 0x01, 0x00, 0x02, 0x91, 0x00, 0x10, 0x17, 0x00, 0x01, 0x00, 0x90, 0x02,
    0x00, 0x08, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0xab, 0x0c, 0xa5,
};
static const uint8_t pass_with_detail[] = {
    0x5a, 0x00, 0x28, 0x51, 0xcd, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x90, 0x02, 0x00, 0x08, 0x08, 0x07,
    0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x90, 0x01, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x30,
    0x01, 0x00, 0x01, 0x01, 0x50, 0x01, 0x00, 0x02, 0x91, 0x00, 0x10, 0x17, 0x00, 0x01, 0x00, 0x74, 0xd2, 0xa5,
};
static const uint8_t two_failures[] = {
    0x5a, 0x00, 0x39, 0x91, 0xc1, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x50, 0x01, 0x00, 0x02, 0x91, 0x00,
    0x90, 0x01, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x30, 0x01, 0x00, 0x01, 0x01, 0x90, 0x02,
    0x00, 0x08, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x90, 0x01, 0x00, 0x08, 0xa5, 0x5a, 0x66, 0x55, 0x44,
    0x33, 0x22, 0x11, 0x30, 0x01, 0x00, 0x01, 0x00, 0x10, 0x17, 0x00, 0x01, 0x01, 0xf0, 0xe3, 0xa5,
};
static const uint8_t bad_value_length[] = {
    0x5a, 0x00, 0x0b, 0x10, 0x14, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x50,
    0x01, 0x00, 0x02, 0x91, 0x00, 0x30, 0x16, 0x00, 0x02, 0x64, 0x76, 0xdd, 0xa5,
};
static const uint8_t short_area[] = {
    0x5a, 0x00, 0x03, 0x11, 0xd2, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x30, 0x16, 0xff, 0x1a, 0x38, 0xa5,
};
static const uint8_t too_many_units[] = {
    0x5a, 0x00, 0x44, 0x51, 0xe0, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xbb, 0x91, 0xa5,
};

static void expect_wire(const uint8_t *wire, int written, const uint8_t *expected, size_t size)
{
    EXPECT(written == (int)size && !memcmp(wire, expected, size));
}

static void check_transmit(void)
{
    uint8_t wire[TLV_FRAME_MAX];
    const uint8_t data[] = {0x5a, 0xa5};
    int n = tlv_pack_heartbeat(sequence, wire, sizeof(wire));
    expect_wire(wire, n, heartbeat, sizeof(heartbeat));
    n = tlv_pack_cmd(0x91, data, sizeof(data), sequence, wire, sizeof(wire));
    expect_wire(wire, n, command, sizeof(command));
    n = tlv_pack_idd_action(21, 1, sequence, wire, sizeof(wire));
    expect_wire(wire, n, idd_enter, sizeof(idd_enter));
    n = tlv_pack_timing(0x25, 0x12345678, sequence, wire, sizeof(wire));
    expect_wire(wire, n, timing, sizeof(timing));
    n = tlv_pack_timing_query(3, sequence, wire, sizeof(wire));
    expect_wire(wire, n, timing_query, sizeof(timing_query));
    n = tlv_pack_frequency(2048, sequence, wire, sizeof(wire));
    expect_wire(wire, n, frequency, sizeof(frequency));

    tlv_frame_t frame;
    frame_init(&frame);
    EXPECT(!tlv_pack(&frame, 0xfaaa, data, sizeof(data)));
    n = tlv_pack_frame(&frame, sequence, wire, sizeof(wire));
    expect_wire(wire, n, extension, sizeof(extension));

    uint8_t before[TLV_FRAME_MAX];
    for (size_t i = 0; i < sizeof(wire); ++i) wire[i] = (uint8_t)i;
    memcpy(before, wire, sizeof(before));
    EXPECT(!tlv_pack_cmd(0x91, wire, TLV_CMD_DATA_MAX, sequence, wire, sizeof(wire) - 1));
    EXPECT(!memcmp(wire, before, sizeof(wire)));
    EXPECT(tlv_pack_cmd(0x91, wire, TLV_CMD_DATA_MAX, sequence, wire, sizeof(wire)) == sizeof(wire));
    EXPECT(tlv_unpack(wire, sizeof(wire), &frame) == 1 && frame.sequence == sequence);
    EXPECT(frame.units[0].type == TLV_TYPE_CMD && frame.units[0].data_len == TLV_VALUE_MAX);
    const uint8_t *value = tlv_unit_get_data(&frame, &frame.units[0]);
    EXPECT(value[0] == 0x91 && value[1] == 0 && !memcmp(value + 2, before, TLV_CMD_DATA_MAX));
    frame.units[0].data_off = frame.payload_used;
    EXPECT(!tlv_pack_frame(&frame, sequence, wire, sizeof(wire)));
}

static void receive_frame(tlv_sm_t *sm, const uint8_t *wire, uint16_t size, tlv_frame_t *frame)
{
    tlv_frame_t direct;
    int count = tlv_unpack(wire, size, &direct);
    EXPECT(count >= 0 && direct.sequence == sequence);
    /* Every split point, including within either CRC. Leave the parser live for
     * the following frame, as when the UART delivers two adjacent packets. */
    for (uint16_t split = 1; split < size; ++split) {
        for (uint16_t i = 0; i < size; ++i) {
            if (i == split) tick += pdMS_TO_TICKS(5);
            EXPECT(tlv_sm_feed(sm, wire[i]) == (i + 1 == size));
        }
        EXPECT(tlv_sm_get_frame(sm, frame) == count && frame->sequence == sequence);
        EXPECT(frame->count == direct.count && frame->payload_used == direct.payload_used);
        EXPECT(!memcmp(frame->payload, direct.payload, direct.payload_used));
        for (int i = 0; i < count; ++i) {
            EXPECT(frame->units[i].type == direct.units[i].type);
            EXPECT(frame->units[i].data_off == direct.units[i].data_off);
            EXPECT(frame->units[i].data_len == direct.units[i].data_len);
        }
        uint8_t encoded[TLV_FRAME_MAX];
        int n = tlv_pack_frame(frame, sequence, encoded, sizeof(encoded));
        expect_wire(encoded, n, wire, size);
    }
}

static void check_receive(void)
{
    tlv_sm_t sm;
    tlv_frame_t frame;
    tlv_sm_init(&sm);
    receive_frame(&sm, heartbeat, sizeof(heartbeat), &frame);
    EXPECT(!frame.count);
    receive_frame(&sm, legacy_heartbeat, sizeof(legacy_heartbeat), &frame);
    EXPECT(frame.count == 1 && frame.units[0].type == TLV_TYPE_HEARTBEAT && !frame.units[0].data_len);
    receive_frame(&sm, extension, sizeof(extension), &frame);
    EXPECT(frame.count == 1 && frame.units[0].type == 0xfaaa);
    receive_frame(&sm, progress, sizeof(progress), &frame);
    rk_report_t report;
    EXPECT(!rk_report_decode(&frame, &report) && report.fields == RK_REPORT_PROGRESS);
    EXPECT(report.result.command_id == 0x91 && report.progress_percent == 100);

    rk_final_result_t result;
    receive_frame(&sm, pass, sizeof(pass), &frame);
    EXPECT(!rk_final_result_decode(&frame, &result) && !result.failed && !result.failure_count);
    EXPECT(result.command_id == 0x91 && result.elapsed_ms == UINT64_C(0x0102030405060708));
    receive_frame(&sm, pass_with_detail, sizeof(pass_with_detail), &frame);
    EXPECT(!rk_final_result_decode(&frame, &result) && !result.failed && !result.failure_count);
    receive_frame(&sm, two_failures, sizeof(two_failures), &frame);
    EXPECT(!rk_final_result_decode(&frame, &result) && result.failed && result.failure_count == 2);
    EXPECT(result.failures[0].die == 1 && result.failures[0].error_address == 0);
    EXPECT(result.failures[1].die == 0 && result.failures[1].error_address == UINT64_C(0x1122334455665aa5));
}

/* Check which layer rejects a line fault. A valid envelope can still carry an
 * incomplete TLV, in which case decoding must discard even its valid prefix. */
static void reject_frame(const uint8_t *wire, uint16_t size, int envelope_ready)
{
    tlv_sm_t sm;
    tlv_frame_t frame;
    tlv_sm_init(&sm);
    memset(&frame, 0xa5, sizeof(frame));
    EXPECT(tlv_unpack(wire, size, &frame) < 0 && frame.count == 0 && frame.payload_used == 0);
    int ready = 0;
    for (uint16_t i = 0; i < size; ++i)
        if (tlv_sm_feed(&sm, wire[i]) == 1) ++ready;
    EXPECT(ready == envelope_ready);
    memset(&frame, 0xa5, sizeof(frame));
    EXPECT(tlv_sm_get_frame(&sm, &frame) < 0 && frame.count == 0 && frame.payload_used == 0);
    receive_frame(&sm, heartbeat, sizeof(heartbeat), &frame);
}

static void check_reception_errors(void)
{
    uint8_t damaged[sizeof(command)];
    memcpy(damaged, command, sizeof(command));
    damaged[3] ^= 1; /* Header CRC */
    reject_frame(damaged, sizeof(damaged), 0);
    memcpy(damaged, command, sizeof(command));
    damaged[sizeof(command) - 2] ^= 1; /* Body CRC */
    reject_frame(damaged, sizeof(damaged), 0);
    reject_frame(bad_value_length, sizeof(bad_value_length), 1);
    reject_frame(too_many_units, sizeof(too_many_units), 1);
    reject_frame(short_area, sizeof(short_area), 0);

    tlv_sm_t sm;
    tlv_sm_init(&sm);
    tick = UINT32_MAX - pdMS_TO_TICKS(50);
    for (size_t i = 0; i < sizeof(command) - 1; ++i) EXPECT(!tlv_sm_feed(&sm, command[i]));
    tick += pdMS_TO_TICKS(RK_BYTE_TIMEOUT_MS) - 1;
    EXPECT(!tlv_sm_check_timeout(&sm, RK_BYTE_TIMEOUT_MS));
    ++tick;
    EXPECT(tlv_sm_check_timeout(&sm, RK_BYTE_TIMEOUT_MS));
    receive_frame(&sm, heartbeat, sizeof(heartbeat), &(tlv_frame_t){0});
}

void test_main(void)
{
    check_transmit();
    check_receive();
    check_reception_errors();
    test_message("PASS: RK fixed wire vectors, UART cuts, CRCs, results and tick wrap\n");
    test_exit(0);
}
