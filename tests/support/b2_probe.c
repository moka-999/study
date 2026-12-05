/* One hex-encoded SPI transaction per line. Emit the public decoder results,
 * streaming parser state, and response bytes from the linked firmware. */
#include "b2_state_machine.h"
#include <stdio.h>
#include <string.h>

static void print_request(const b2_request_t *r)
{
    printf(" %llu,%u,%u,%u,%u,%u,%u,%u,%u", (unsigned long long)r->sequence, (unsigned)r->command, (unsigned)r->status,
           r->has_tester_id, r->tester_id, r->thermal_mask, r->thermal_mode[0], r->thermal_mode[1], r->thermal_mode[2]);
}

static void probe_responses(void)
{
    static const struct {
        uint8_t tester;
        uint8_t site;
    } stations[] = {
        {0U, 1U}, {1U, 0U}, {21U, 8U}, {22U, 1U}, {0U, 9U},
    };
    static const size_t capacities[] = {0U, 26U, 27U, 36U, 37U, 38U};
    b2_request_t request = {.sequence = UINT64_C(0xff0123456789abcd), .command = 0x1234U};
    for (unsigned status = 0; status <= B2_STATUS_FAILED + 1; ++status) {
        for (size_t i = 0; i < sizeof(stations) / sizeof(stations[0]); ++i) {
            for (size_t k = 0; k < sizeof(capacities) / sizeof(capacities[0]); ++k) {
                uint8_t out[B2_RESPONSE_SIZE + 1U];
                memset(out, 0xcc, sizeof(out));
                size_t n = b2_response_build(&request, (b2_status_t)status, stations[i].tester, stations[i].site, out,
                                             capacities[k]);
                printf("%u %zu %zu %zu ", status, i, capacities[k], n);
                for (size_t j = 0; j < sizeof(out); ++j) printf("%02x", out[j]);
                putchar('\n');
            }
        }
    }
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "responses") == 0) {
        probe_responses();
        return ferror(stdout);
    }
    static char line[(B2_MAX_FRAME + 1U) * 2U + 3U];
    uint8_t bytes[B2_MAX_FRAME + 1U];
    while (fgets(line, sizeof(line), stdin)) {
        size_t size = strcspn(line, "\r\n") / 2U;
        if (size > sizeof(bytes)) return 1;
        b2_state_machine_t sm;
        b2_sm_begin(&sm);
        for (size_t i = 0; i < size; ++i) {
            unsigned value;
            if (sscanf(line + i * 2U, "%2x", &value) != 1) return 1;
            bytes[i] = (uint8_t)value;
            b2_sm_feed(&sm, bytes[i]);
        }
        b2_request_t whole = {0}, streamed = {0};
        int ok = b2_request_decode(bytes, size, &whole);
        int ready = b2_sm_end(&sm, &streamed);
        printf("%d %d %u %zu %zu", ok, ready, (unsigned)sm.state, sm.used, sm.expected);
        print_request(&whole);
        print_request(&streamed);
        if (ok) {
            uint8_t response[B2_RESPONSE_SIZE];
            size_t n = b2_response_build(&whole, whole.status, 2U, 3U, response, sizeof(response));
            for (size_t i = 0; i < n; ++i) printf("%02x", response[i]);
        }
        putchar('\n');
    }
    return ferror(stdin) || ferror(stdout);
}
