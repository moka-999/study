#include "support/qemu_assert.h"
#include "pc_test_message.h"
#include "rk_timing_readback.h"
#include "rk_task_control.h"
#include "rk_trace.h"
#include "pwr_ctrl.h"
#include "uart_router.h"
#include "FreeRTOS.h"
#include "task.h"
#include <stdio.h>
#include <string.h>

/* External field order, including the reserved RK readback index at 2. */
static const char *const names[] = {
    "CASWriteLatency", "CASReadLatency", NULL,   "tREFI",   "tWR",  "tRTP", "tRCD", "tRP",
    "tRASmin",         "tRASmax",        "tWTR", "tRFCmin", "tFAW", "tCCD", "tRRD", "BL"};
static TickType_t now;
static uint64_t next_seq = UINT64_MAX - 3;
static uint64_t last_seq;
static unsigned sent, values, missing, batch_size, batch_received;
static int fail_tx, off, stopping, handoff;
static uint8_t last_index;
static uint16_t last_command;

void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}
TickType_t xTaskGetTickCount(void)
{
    return now;
}
int rk_task_stopping(void)
{
    return stopping;
}
int handoff_mcu_tlv_allowed(void)
{
    return !handoff;
}
pwr_ctrl_state_t pwr_ctrl_get_state(void)
{
    return off ? PWR_CTRL_STATE_OFF : PWR_CTRL_STATE_ON;
}
uint64_t rk_link_next_sequence(void)
{
    return next_seq++;
}
void rk_link_note_queued(uint64_t seq)
{
    rk_timing_readback_note_queued(seq);
}
void rk_trace_sent(uint16_t command, const uint8_t *wire, int length, int queued)
{
    (void)wire;
    EXPECT(length > 0 && command == last_command && queued == !fail_tx);
}
void rk_trace_timing_values(uint8_t index, const rk_timing_readback_t *r)
{
    EXPECT(r->present == 1U && r->values[0] == index + 100U);
    char event[32];
    snprintf(event, sizeof event, "reply %u\n", (unsigned)index);
    test_message(event);
    ++values;
}
void rk_trace_timing_unavailable(uint8_t index, const char *reason)
{
    char event[48];
    snprintf(event, sizeof event, "unavailable %u %s\n", (unsigned)index, reason);
    test_message(event);
    ++missing;
}
void rk_trace_timing_summary(unsigned received, unsigned total)
{
    batch_size = total;
    batch_received = received;
    char event[32];
    snprintf(event, sizeof event, "summary %u/%u\n", received, total);
    test_message(event);
}

int uart_send(int id, uint8_t *wire, uint16_t length)
{
    EXPECT(id == UART_PORT_RK_PROTOCOL);
    tlv_frame_t frame;
    EXPECT(tlv_unpack(wire, length, &frame) == 2);
    const uint8_t *cmd = tlv_unit_get_data(&frame, &frame.units[0]);
    EXPECT(frame.units[0].type == TLV_TYPE_CMD && frame.units[0].data_len == 2U);
    last_command = cmd[0] | ((uint16_t)cmd[1] << 8);
    last_index = tlv_unit_get_data(&frame, &frame.units[1])[0];
    last_seq = frame.sequence;
    ++sent;
    static const char hex[] = "0123456789abcdef";
    char line[2 * TLV_TIMING_FRAME_SIZE + 2U];
    EXPECT(length <= TLV_TIMING_FRAME_SIZE);
    for (unsigned i = 0; i < length; ++i) {
        line[i * 2U] = hex[wire[i] >> 4];
        line[i * 2U + 1U] = hex[wire[i] & 15U];
    }
    line[length * 2U] = '\n';
    line[length * 2U + 1U] = '\0';
    test_message(line);
    return fail_tx ? -1 : 0;
}
static void reply(uint8_t index, uint64_t seq)
{
    tlv_frame_t f;
    frame_init(&f);
    f.sequence = seq;
    const uint8_t cmd[] = {0x43, 0};
    const uint8_t data[] = {(uint8_t)(index + 100U), 0, 0, 0};
    EXPECT(tlv_pack(&f, TLV_TYPE_RESULT_CMD, cmd, sizeof cmd) == 0);
    EXPECT(tlv_pack(&f, TLV_TYPE_TIMING_INDEX, &index, 1) == 0);
    EXPECT(tlv_pack(&f, TLV_TYPE_TIMING_CH0, data, sizeof data) == 0);
    EXPECT(rk_timing_readback_receive(&f) == 1);
}
static void check_catalog(void)
{
    unsigned pc = 0;
    for (unsigned i = 0; i <= UINT8_MAX; ++i) {
        const char *name = rk_timing_index_name(i);
        if (i >= 16U || !names[i]) {
            EXPECT(name == NULL);
            continue;
        }
        EXPECT(name && strcmp(name, names[i]) == 0);
        EXPECT(pc_timing_field_index(names[i]) == (int)pc);
        EXPECT(pc_timing_command(pc++) == 0x25U + i);
    }
    EXPECT(pc == 15U && pc_timing_field_index("Freq") == 15 && pc_timing_field_index("freq") == -1);
    EXPECT(pc_timing_command(15) == 0 && pc_timing_command(UINT32_MAX) == 0);
    for (unsigned cmd = 0; cmd <= UINT16_MAX; ++cmd)
        EXPECT(rk_is_timing_command(cmd) == (cmd >= 0x25U && cmd <= 0x34U && cmd != 0x27U));
}

static void admission(void)
{
    off = stopping = handoff = 1;
    EXPECT(strcmp(rk_task_set_timing(0x27, 0), "invalidTiming") == 0);
    EXPECT(strcmp(rk_task_check_timing("unknown"), "invalidTiming") == 0);
    EXPECT(strcmp(rk_task_set_timing(0x25, 0), "powerOff") == 0);
    EXPECT(strcmp(rk_task_check_timing("BL"), "powerOff") == 0);
    off = 0;
    EXPECT(strcmp(rk_task_set_timing(0x25, 0), "busy") == 0);
    EXPECT(strcmp(rk_task_check_timing("BL"), "stopping") == 0);
    stopping = 0;
    EXPECT(strcmp(rk_task_set_timing(0x25, 0), "uartHandoff") == 0);
    EXPECT(strcmp(rk_task_check_timing("BL"), "uartHandoff") == 0);
    handoff = 0;
    EXPECT(strcmp(rk_task_set_timing(0x25, 0), "notReady") == 0);
}
static void startup_scan(void)
{
    rk_timing_readback_arm(1);
    rk_timing_readback_heartbeat_tx(next_seq);
    rk_timing_readback_heartbeat_rx(next_seq);
    EXPECT(rk_timing_startup_ready() && !rk_timing_readback_busy());
    EXPECT(!rk_timing_readback_poll(RK_READBACK_STARTUP));
    rk_timing_readback_settings_done();
    for (unsigned i = 0; i < 16; ++i) {
        if (!names[i]) continue;
        EXPECT(rk_timing_readback_poll(RK_READBACK_STARTUP));
        EXPECT(last_command == 0x43U && last_index == i);
        reply(i, last_seq);
    }
    EXPECT(values == 15 && sent == 15 && !rk_timing_readback_busy());
}

static void manual_queries(void)
{
    for (unsigned i = 0; i < 16; ++i) {
        if (!names[i]) continue;
        EXPECT(!rk_task_set_timing(0x25U + i, UINT32_C(0xa5a50000) + i));
        EXPECT(rk_timing_manual_write_poll() && last_command == 0x25U + i);
        EXPECT(rk_timing_readback_poll(RK_READBACK_MANUAL) && last_command == 0x43U && last_index == i);
        EXPECT(rk_task_set_pending());
        reply(i, last_seq);
        EXPECT(!rk_task_set_pending());
    }
    EXPECT(rk_task_check_timing("all") == NULL);
    for (unsigned i = 0; i < 16; ++i) {
        if (!names[i]) continue;
        fail_tx = (i == 0U);
        EXPECT(rk_timing_readback_poll(RK_READBACK_MANUAL) && last_index == i);
        if (fail_tx) continue;
        if (i == 1U) {
            now += pdMS_TO_TICKS(RK_TIMING_READBACK_TIMEOUT_MS);
            reply(i, last_seq);
            EXPECT(rk_timing_readback_poll(RK_READBACK_MANUAL));
        } else reply(i, last_seq);
    }
    EXPECT(!rk_timing_readback_manual_pending() && batch_size == 15 && batch_received == 13 && missing == 2);
    /* Two outstanding manual requests. Repeated poll must not send a duplicate. */
    EXPECT(!rk_task_check_timing("BL") && !rk_task_check_timing("tREFI"));
    unsigned before = sent;
    EXPECT(rk_timing_readback_poll(RK_READBACK_MANUAL) && last_index == 3U);
    EXPECT(rk_timing_readback_poll(RK_READBACK_MANUAL) && last_index == 15U);
    EXPECT(rk_timing_readback_poll(RK_READBACK_MANUAL) && sent == before + 2);
    EXPECT(strcmp(rk_task_set_timing(0x28, 9), "busy") == 0);
    reply(15, last_seq);
    rk_timing_readback_cancel();
    EXPECT(missing == 3 && !rk_timing_readback_manual_pending());

    rk_timing_readback_arm(1);
    rk_timing_readback_heartbeat_tx(next_seq);
    rk_timing_readback_heartbeat_rx(next_seq);
    EXPECT(!rk_task_set_timing(0x25, 5));
    EXPECT(strcmp(rk_task_set_timing(0x26, 6), "busy") == 0);
    EXPECT(!rk_timing_readback_poll(RK_READBACK_MANUAL));
    fail_tx = 1;
    EXPECT(!rk_timing_manual_write_poll() && !rk_task_set_pending());
    fail_tx = 0;
    EXPECT(!rk_task_set_timing(0x26, 6));
    rk_timing_readback_power_off();
    EXPECT(!rk_timing_manual_write_poll() && !rk_task_set_pending() && missing == 5);
}
void test_main(void)
{
    now = UINT32_MAX - 350U;
    check_catalog();
    admission();
    startup_scan();
    manual_queries();
    test_message("PASS: RK timing\n");
    test_exit(0);
}
