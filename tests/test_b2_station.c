/* Fixed wire examples, with independent bitwise Modbus CRCs. Only the physical
 * SPI, clock, queue scheduling and station outputs are substituted. */
#include "support/qemu_assert.h"
#include "b2_protocol.h"
#include "b2_service.h"
#include "b2_spi.h"
#include "b2_task.h"
#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include <string.h>

static const uint8_t first[] = {0x5a, 0x00, 0x11, 0x91, 0xdf, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                0x00, 0x07, 0x50, 0x00, 0x00, 0x02, 0x04, 0x00, 0x30, 0x03, 0x00,
                                0x01, 0x01, 0xa0, 0x05, 0x00, 0x02, 0x01, 0x01, 0x9d, 0xf2, 0xa5};
static const uint8_t collision[] = {0x5a, 0x00, 0x11, 0x91, 0xdf, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                    0x00, 0x07, 0x50, 0x00, 0x00, 0x02, 0x04, 0x00, 0x30, 0x03, 0x00,
                                    0x01, 0x02, 0xa0, 0x05, 0x00, 0x02, 0x01, 0x01, 0xae, 0xf2, 0xa5};
static const uint8_t change[] = {0x5a, 0x00, 0x11, 0x91, 0xdf, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                 0x00, 0x08, 0x50, 0x00, 0x00, 0x02, 0x04, 0x00, 0x30, 0x03, 0x00,
                                 0x01, 0x02, 0xa0, 0x05, 0x00, 0x02, 0x01, 0x01, 0x9d, 0xe5, 0xa5};
static const uint8_t retry[] = {0x5a, 0x00, 0x11, 0x91, 0xdf, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                0x00, 0x09, 0x50, 0x00, 0x00, 0x02, 0x04, 0x00, 0x30, 0x03, 0x00,
                                0x01, 0x02, 0xa0, 0x05, 0x00, 0x02, 0x01, 0x01, 0xcc, 0x19, 0xa5};
static const uint8_t ok_first[] = {0x5a, 0x00, 0x15, 0x90, 0x1c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07,
                                   0x50, 0x01, 0x00, 0x02, 0x04, 0x00, 0x30, 0x02, 0x00, 0x01, 0x00, 0x30, 0x03,
                                   0x00, 0x01, 0x01, 0x30, 0x04, 0x00, 0x01, 0x03, 0x94, 0x0b, 0xa5};
static const uint8_t invalid_collision[] = {0x5a, 0x00, 0x0b, 0x10, 0x14, 0x00, 0x00, 0x00, 0x00,
                                            0x00, 0x00, 0x00, 0x07, 0x50, 0x01, 0x00, 0x02, 0x04,
                                            0x00, 0x30, 0x02, 0x00, 0x01, 0x01, 0xc4, 0xde, 0xa5};
static const uint8_t busy[] = {0x5a, 0x00, 0x0b, 0x10, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x50,
                               0x01, 0x00, 0x02, 0x04, 0x00, 0x30, 0x02, 0x00, 0x01, 0x02, 0x90, 0xcb, 0xa5};
static const uint8_t ok_change[] = {0x5a, 0x00, 0x15, 0x90, 0x1c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09,
                                    0x50, 0x01, 0x00, 0x02, 0x04, 0x00, 0x30, 0x02, 0x00, 0x01, 0x00, 0x30, 0x03,
                                    0x00, 0x01, 0x02, 0x30, 0x04, 0x00, 0x01, 0x03, 0xfb, 0xb4, 0xa5};

typedef struct {
    const uint8_t *input;
    size_t input_size;
    const uint8_t *output;
    size_t output_size;
    uint32_t elapsed;
} transaction_t;

static const transaction_t cases[] = {
    {first, sizeof first, ok_first, sizeof ok_first, 0U},
    {first, sizeof first, ok_first, sizeof ok_first, 1U},
    {collision, sizeof collision, invalid_collision, sizeof invalid_collision, 1U},
    {first, sizeof first - 1U, NULL, 0U, 1U},
    {NULL, 0U, NULL, 0U, 2999U},
    {first, sizeof first, ok_first, sizeof ok_first, 0U},
    {change, sizeof change, busy, sizeof busy, 1U},
    {retry, sizeof retry, ok_change, sizeof ok_change, 1U},
};
static size_t step;
static uint32_t tick = UINT32_MAX - 100U;
/* Allocation retry is an internal startup check. A baseline run can use the original single call. */
#ifndef CHECK_B2_QUEUE_RETRY
#define CHECK_B2_QUEUE_RETRY 1
#endif
static unsigned attempts, writes, mode_updates, clears, published, exchanges;
static int request_full, reply_full;
static uint8_t applied_tester;
static b2_request_t queued_request;
static b2_service_reply_t queued_reply;
#define REQUEST_QUEUE ((QueueHandle_t)1)
#define REPLY_QUEUE ((QueueHandle_t)2)

void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}
uint32_t HAL_GetTick(void)
{
    return tick;
}
void vTaskDelete(TaskHandle_t task)
{
    (void)task;
    EXPECT(0);
}
int b1_maintenance_active(void)
{
    return 0;
}
int pc_power_service_busy(void)
{
    return 0;
}
int handoff_mcu_busy(void)
{
    return 0;
}
/* The active operation and the open round have separate lifetimes. */
int pc_test_service_busy(void)
{
    return step == 6U;
}
int pc_test_maintenance_busy(void)
{
    return step == 6U || step == 7U;
}
uint8_t b2_board_site_id(void)
{
    return 3U;
}
int network_config_set_tester(uint8_t tester, uint8_t site)
{
    EXPECT(site == 3U);
    ++writes;
    applied_tester = tester;
    return 1;
}
int pc_test_round_update_modes(uint8_t mask, const uint8_t modes[3])
{
    EXPECT(mask == 2U);
    if (modes[1]) ++mode_updates;
    else ++clears;
    return 1;
}

QueueHandle_t xQueueGenericCreate(UBaseType_t slots, UBaseType_t size, uint8_t type)
{
    EXPECT(slots == 1U && type == queueQUEUE_TYPE_BASE);
    ++attempts;
    if (size == sizeof(b2_request_t)) return REQUEST_QUEUE;
    EXPECT(size == sizeof(b2_service_reply_t));
    return CHECK_B2_QUEUE_RETRY && attempts == 2U ? NULL : REPLY_QUEUE;
}
BaseType_t xQueueGenericSend(QueueHandle_t queue, const void *item, TickType_t wait, BaseType_t pos)
{
    EXPECT(pos == queueSEND_TO_BACK);
    if (queue == REQUEST_QUEUE) {
        EXPECT(!request_full && wait == portMAX_DELAY);
        queued_request = *(const b2_request_t *)item;
        request_full = 1;
        ++exchanges;
    } else {
        EXPECT(queue == REPLY_QUEUE && !reply_full && !wait);
        queued_reply = *(const b2_service_reply_t *)item;
        reply_full = 1;
    }
    return pdPASS;
}
BaseType_t xQueueReceive(QueueHandle_t queue, void *item, TickType_t wait)
{
    if (queue == REQUEST_QUEUE) {
        EXPECT(!wait);
        if (!request_full) return pdFAIL;
        *(b2_request_t *)item = queued_request;
        request_full = 0;
    } else {
        EXPECT(queue == REPLY_QUEUE && wait == portMAX_DELAY && !reply_full);
        b2_service_poll(0);
        EXPECT(reply_full);
        *(b2_service_reply_t *)item = queued_reply;
        reply_full = 0;
    }
    return pdPASS;
}

int b2_spi_start(void)
{
    return 1;
}
int b2_spi_receive(b2_spi_packet_t *p)
{
    const transaction_t *t = &cases[step];
    tick += t->elapsed;
    if (!t->input) return 0;
    p->token = (uint32_t)step + 1U;
    p->length = (uint16_t)t->input_size;
    memcpy(p->data, t->input, t->input_size);
    return 1;
}
int b2_spi_publish(uint32_t token, const uint8_t *bytes, size_t length)
{
    EXPECT(token == step + 1U && cases[step].output && length == cases[step].output_size);
    EXPECT(memcmp(bytes, cases[step].output, length) == 0);
    ++published;
    return 1;
}
void vTaskDelay(TickType_t ticks)
{
    EXPECT(ticks == pdMS_TO_TICKS(1U));
    b2_link_diagnostics_t link;
    b2_link_diagnostics(&link);
    uint8_t modes[B2_MIRROR_COUNT];
    b2_service_poll(0);
    if (step == 4U) {
        EXPECT(!link.online && b2_service_thermal_modes(modes) == 0U && clears == 1U);
    } else {
        EXPECT(link.online && b2_service_thermal_modes(modes) == 2U && modes[1] == 1U);
    }
    if (++step < sizeof cases / sizeof cases[0]) return;
    EXPECT(link.valid_requests == 6U && link.invalid_frames == 1U && link.duplicate_requests == 1U);
    EXPECT(link.session == 2U && exchanges == 4U && published == 6U);
    EXPECT(writes == 2U && mode_updates == 3U && applied_tester == 2U);
    EXPECT(b2_service_site_id() == 3U && b2_service_tester_id() == 2U);
    test_message("PASS: B2 SPI station\n");
    test_exit(0);
}
void test_main(void)
{
    if (CHECK_B2_QUEUE_RETRY) {
        EXPECT(!b2_service_prepare());
        EXPECT(b2_service_prepare() && b2_service_prepare() && attempts == 3U);
    } else {
        EXPECT(b2_service_prepare() && attempts == 2U);
    }
    StartB2Task(NULL);
    EXPECT(0);
}
