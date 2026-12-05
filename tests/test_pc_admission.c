/* Exercise dispatch through its normal entry, stopping at the command parser.
 * An admitted request is marked here before any hardware or business handler. */
#include "pc_dispatch.h"
#include "pc_request_schema.h"
#include "support/qemu_assert.h"
#include <stdio.h>

static unsigned state;
static char probes[12];
static unsigned probe_count;
static int parsed;
enum { CLOSED = 1, MAINTENANCE = 2, SETTING = 4, TEST = 8, POWER = 16, HANDOFF = 32, ALLOW_ON = 64, ALLOW_OFF = 128 };
static int observe(char port, int value)
{
    EXPECT(probe_count + 1U < sizeof(probes));
    probes[probe_count++] = port;
    probes[probe_count] = 0;
    return value;
}
int pc_site_enabled(void)
{
    return observe('s', !(state & CLOSED));
}
int b1_maintenance_active(void)
{
    return observe('m', state & MAINTENANCE);
}
int rk_task_set_pending(void)
{
    return observe('r', state & SETTING);
}
int pc_test_service_busy(void)
{
    return observe('t', state & TEST);
}
int pc_power_service_busy(void)
{
    return observe('p', state & POWER);
}
int handoff_mcu_busy(void)
{
    return observe('h', state & HANDOFF);
}
int handoff_mcu_power_allowed(int off)
{
    return observe(off ? 'f' : 'n', state & (off ? ALLOW_OFF : ALLOW_ON));
}
pc_json_result_t __wrap_pc_request_parse_by_command(uint16_t cmd, const uint8_t *bytes, size_t len, cJSON **out)
{
    (void)cmd;
    (void)bytes;
    (void)len;
    (void)out;
    parsed = 1;
    return PC_JSON_ERROR_ARGUMENT;
}
void unexpected_port(void)
{
    EXPECT(0);
}

void test_main(void)
{
    static const unsigned commands[] = {1,     2,     6,     0x101, 0x102, 0x103, 0x104, 0x105, 0x106, 0x107, 0x108,
                                        0x109, 0x10a, 0x10b, 0x10c, 0x10d, 0x10e, 0x10f, 0x501, 0x502, 0x503, 0x504,
                                        0x505, 0x506, 0x507, 0x508, 0x509, 0x601, 0x602, 0x701, 0x901, 0xffff};
    static const uint8_t body[] = "{\"algorithmIndex\":4294967295}";
    static pc_dispatch_response_t resp;
    static const char digits[] = "0123456789abcdef";
    for (state = 0; state < 256; ++state) {
        for (unsigned i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i) {
            pc_protocol_frame_t req = {.command_id = commands[i], .json = body, .json_length = sizeof(body) - 1U};
            probe_count = 0;
            parsed = 0;
            int rc = pc_dispatch_handle(&req, 0xff001122U, &resp);
            EXPECT(rc == PC_DISPATCH_RESPONSE_READY && resp.length < 160U);
            char line[384];
            int pos = snprintf(line, sizeof(line), "%u %04x %d %s ", state, commands[i], parsed, probes);
            for (unsigned j = 0; j < resp.length; ++j) {
                line[pos++] = digits[resp.data[j] >> 4];
                line[pos++] = digits[resp.data[j] & 15U];
            }
            line[pos++] = '\n';
            line[pos] = 0;
            test_message(line);
        }
    }
    test_message("PASS: PC admission matrix\n");
    test_exit(0);
}
