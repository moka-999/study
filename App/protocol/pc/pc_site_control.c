/* B1站点开关由TCP任务串行推进；多个在途010C共用一次实际下电。 */
#include "pc_site_control.h"
#include "test_execution.h"
#include "test_board.h"

typedef enum { SITE_OPEN, SITE_CLOSING, SITE_CLOSED, SITE_STOP_FAILED } site_state_t;
static site_state_t s_state = SITE_OPEN;
static pc_site_config_t s_requested;

/* TCP可以在一次recv中交付多条开关指令。每条accepted各保留一个终态，不借用JSON或堆。 */
#define SITE_REPLY_CAPACITY 16U
static struct {
    uint8_t enabled, mirror_mask, ready;
    business_error_t error;
} s_replies[SITE_REPLY_CAPACITY];
static unsigned s_head, s_count;

int pc_site_enabled(void)
{
    return s_state == SITE_OPEN;
}

int pc_site_maintenance_busy(void)
{
    return s_state == SITE_CLOSING || s_state == SITE_STOP_FAILED || s_count != 0U;
}

business_error_t pc_site_configure(const pc_site_config_t *config, int *deferred)
{
    *deferred = 0;
    if (!test_board_site_matches(config)) return BUSINESS_INVALID_ARGUMENT;
    int closing = s_state == SITE_CLOSING;
    int needs_stop = s_state == SITE_STOP_FAILED || (!config->enabled && s_state == SITE_OPEN);
    /* 先预留原连接应答位置；超出容量的请求没有被受理，不改变已提交的快照。 */
    if (s_count == SITE_REPLY_CAPACITY) return BUSINESS_BUSY;
    if (closing || needs_stop || s_count) {
        unsigned tail = (s_head + s_count) % SITE_REPLY_CAPACITY;
        s_replies[tail].enabled = config->enabled;
        s_replies[tail].mirror_mask = config->mirror_mask;
        s_replies[tail].ready = !closing && !needs_stop;
        s_replies[tail].error = BUSINESS_OK;
        ++s_count;
        *deferred = 1;
    }
    s_requested = *config;
    if (needs_stop) {
        s_state = SITE_CLOSING;
        test_board_apply_site_outputs(0U, 0U);
        pc_test_service_stop_site();
    } else if (!closing) {
        s_state = config->enabled ? SITE_OPEN : SITE_CLOSED;
        test_board_apply_site_outputs(config->enabled, config->mirror_mask);
    }
    return BUSINESS_OK;
}

void pc_site_stop_finished(business_error_t error)
{
    if (s_state != SITE_CLOSING) return;
    s_state = SITE_STOP_FAILED;
    if (!error) {
        s_state = s_requested.enabled ? SITE_OPEN : SITE_CLOSED;
        if (s_requested.enabled) test_board_apply_site_outputs(1U, s_requested.mirror_mask);
    }
    for (unsigned i = 0U; i < s_count; ++i) {
        unsigned index = (s_head + i) % SITE_REPLY_CAPACITY;
        if (s_replies[index].ready) continue;
        s_replies[index].ready = 1U;
        s_replies[index].error = error;
        /* OFF已实际完成。等待中的开站快照若被后来不同的快照覆盖，不能报已生效。 */
        if (!error && s_replies[index].enabled &&
            (!s_requested.enabled || s_replies[index].mirror_mask != s_requested.mirror_mask))
            s_replies[index].error = BUSINESS_CANCELLED;
    }
}

int pc_site_take_reply(business_error_t *error)
{
    if (!s_count || !s_replies[s_head].ready) return 0;
    *error = s_replies[s_head].error;
    s_head = (s_head + 1U) % SITE_REPLY_CAPACITY;
    --s_count;
    return 1;
}

void pc_site_disconnected(void)
{
    s_head = s_count = 0U;
}
