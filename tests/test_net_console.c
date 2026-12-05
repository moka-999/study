#include "support/qemu_assert.h"
#include "net_console.h"
#include "log_console.h"
#include "handoff_mcu.h"
#include "uart_router.h"
#include "pwr_ctrl.h"
#include "FreeRTOS.h"
#include "task.h"
#include "result_led.h"
#include "rk_ddr_capacity.h"
#include "lwip/netif.h"
#include "lwip/stats.h"
#include "lwip/tcp.h"
#include "lwip/tcpip.h"
#include <stdio.h>
#include <string.h>

struct netif gnetif;
struct stats_ lwip_stats;
static struct stats_mem pool = {.avail = 4};
static struct tcp_pcb listener, peers[2];
static tcp_accept_fn accept_peer;
static uint32_t now, pending_ack[2];
static uint8_t output[2][4096];
static size_t written[2];
void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}
u32_t sys_now(void)
{
    return now;
}
err_t tcpip_try_callback(tcpip_callback_fn cb, void *context)
{
    cb(context);
    return ERR_OK;
}
struct tcp_pcb *tcp_new_ip_type(u8_t type)
{
    EXPECT(type == IPADDR_TYPE_V4);
    return &listener;
}
void tcp_setprio(struct tcp_pcb *pcb, u8_t prio)
{
    EXPECT(pcb == &listener && prio == TCP_PRIO_MIN);
}
err_t tcp_bind(struct tcp_pcb *pcb, const ip_addr_t *addr, u16_t port)
{
    EXPECT(pcb == &listener && addr->addr == gnetif.ip_addr.addr && port == 8889);
    return ERR_OK;
}
struct tcp_pcb *tcp_listen_with_backlog(struct tcp_pcb *pcb, u8_t backlog)
{
    EXPECT(pcb == &listener && backlog == 1);
    return pcb;
}
void tcp_accept(struct tcp_pcb *pcb, tcp_accept_fn cb)
{
    EXPECT(pcb == &listener);
    accept_peer = cb;
}
err_t tcp_close(struct tcp_pcb *pcb)
{
    EXPECT(pcb == &listener);
    accept_peer = NULL;
    return ERR_OK;
}
void tcp_arg(struct tcp_pcb *pcb, void *arg)
{
    pcb->callback_arg = arg;
}
void tcp_sent(struct tcp_pcb *pcb, tcp_sent_fn cb)
{
    pcb->sent = cb;
}
void tcp_recv(struct tcp_pcb *pcb, tcp_recv_fn cb)
{
    pcb->recv = cb;
}
void tcp_err(struct tcp_pcb *pcb, tcp_err_fn cb)
{
    pcb->errf = cb;
}
void tcp_abort(struct tcp_pcb *pcb)
{
    EXPECT(!pcb->callback_arg);
}
void tcp_recved(struct tcp_pcb *pcb, u16_t length)
{
    EXPECT(pcb->callback_arg && length);
}
err_t tcp_output(struct tcp_pcb *pcb)
{
    EXPECT(pcb->callback_arg);
    return ERR_OK;
}
err_t tcp_write(struct tcp_pcb *pcb, const void *src, u16_t length, u8_t flags)
{
    unsigned i = (unsigned)(pcb - peers);
    EXPECT(i < 2 && flags == TCP_WRITE_FLAG_COPY && (pending_ack[i] + length <= 1024));
    EXPECT(written[i] + length <= sizeof(output[i]));
    memcpy(output[i] + written[i], src, length);
    written[i] += length;
    pending_ack[i] += length;
    return ERR_OK;
}
u8_t pbuf_free(struct pbuf *p)
{
    (void)p;
    return 1;
}
u16_t pbuf_copy_partial(const struct pbuf *p, void *dst, u16_t len, u16_t offset)
{
    EXPECT((unsigned)len + offset <= p->len);
    memcpy(dst, (uint8_t *)p->payload + offset, len);
    return len;
}
static void poll(void)
{
    now += 20;
    net_console_process();
}
static err_t rx(unsigned slot, void *data, u16_t size)
{
    struct pbuf p = {.payload = data, .len = size, .tot_len = size};
    struct tcp_pcb *peer = &peers[slot];
    return peer->recv(peer->callback_arg, peer, &p, ERR_OK);
}
static void ack(unsigned slot)
{
    struct tcp_pcb *peer = &peers[slot];
    EXPECT(peer->sent(peer->callback_arg, peer, pending_ack[slot]) == ERR_OK);
    pending_ack[slot] = 0;
}
static char rk_output[32];
static size_t rk_used;
static unsigned handoff_requests;
int uart_poll_rx(int id, uint8_t *buffer, uint16_t length)
{
    (void)buffer;
    (void)length;
    EXPECT(id == UART_PORT_RK_DEBUG || id == UART_PORT_CONSOLE);
    return 0;
}
int uart_send(int id, uint8_t *data, uint16_t length)
{
    if (id == UART_PORT_RK_DEBUG) {
        EXPECT(rk_used + length < sizeof(rk_output));
        memcpy(rk_output + rk_used, data, length);
        rk_used += length;
    } else EXPECT(id == UART_PORT_CONSOLE);
    return IF_OK;
}
uint32_t HAL_GetTick(void)
{
    return now;
}
pwr_ctrl_state_t pwr_ctrl_get_state(void)
{
    return PWR_CTRL_STATE_OFF;
}
void rk_ddr_capacity_observe(bool powered, const uint8_t *bytes, int length)
{
    (void)bytes;
    EXPECT(!powered && !length);
}
int handoff_mcu_console_request(handoff_command_t command)
{
    EXPECT(command == HANDOFF_COMMAND_RK);
    ++handoff_requests;
    return 1;
}
int b1_maintenance_active(void)
{
    return 0;
}
int network_config_save_boot_ip(const char *address)
{
    (void)address;
    EXPECT(0);
    return 0;
}
/* The original app-b1 console uses a task for boot-IP storage. These power and
 * session scenarios must never start a storage operation in either revision. */
BaseType_t xTaskCreate(TaskFunction_t code, const char *name, configSTACK_DEPTH_TYPE depth, void *arg,
                       UBaseType_t priority, TaskHandle_t *handle)
{
    (void)code;
    (void)name;
    (void)depth;
    (void)arg;
    (void)priority;
    (void)handle;
    EXPECT(0);
    return pdFAIL;
}
void vTaskDelete(TaskHandle_t handle)
{
    (void)handle;
    EXPECT(0);
}
int config_save_submit(void (*save)(void))
{
    (void)save;
    EXPECT(0);
    return 0;
}
const char *rk_task_check_timing(const char *name)
{
    (void)name;
    EXPECT(0);
    return NULL;
}
HAL_StatusTypeDef result_led_set_all(const result_led_state_t states[RESULT_LED_TARGET_COUNT])
{
    (void)states;
    EXPECT(0);
    return HAL_ERROR;
}
static void clear_outputs(void)
{
    for (unsigned i = 0; i < 2; ++i) {
        if (pending_ack[i]) ack(i);
        written[i] = 0;
    }
}
static void command(unsigned i, char *text)
{
    EXPECT(rx(i, text, strlen(text)) == ERR_OK);
}
static void expect_reply(unsigned i, const char *reply)
{
    EXPECT(written[i] == strlen(reply) && !memcmp(output[i], reply, written[i]));
}
static void test_sources(void)
{
    log_console_start();
    log_console_process();
    poll();
    for (unsigned i = 0; i < 2; ++i)
        expect_reply(i, "\r\n[net console] connected; source=mcu; type status or log rk\r\n");
    clear_outputs();
    command(0, "log ");
    command(1, "log ");
    log_console_process();
    command(0, "rk\r\n");
    command(1, "rk\r\n");
    log_console_process();
    poll();
    expect_reply(0, "\r\n[log] source=rk\r\n");
    expect_reply(1, "\r\n[log] source=rk read-only; other console owns input\r\n");
    clear_outputs();
    command(0, "echo hello\rlog mc");
    command(1, "ignore\rlog mcu\r\n");
    log_console_process();
    poll();
    EXPECT(!strcmp(rk_output, "echo hello\r"));
    expect_reply(0, "");
    expect_reply(1, "\r\n[log] source=mcu\r\n");
    clear_outputs();
    command(0, "u\r\n");
    command(1, "net rk\r\n");
    log_console_process();
    poll();
    expect_reply(0, "\r\n[log] source=mcu\r\n");
    expect_reply(1, "\r\n[handoff] command queued\r\n");
    EXPECT(handoff_requests == 1 && !strcmp(rk_output, "echo hello\r"));
    clear_outputs();
}

static void test_power_commands(void)
{
    static const struct {
        char *input;
        log_console_power_request_t action;
        const char *queued;
        const char *completed;
    } cases[] = {
        {"start rk\r", LOG_CONSOLE_POWER_START_RK, "start rk",
         "power ON; LPDDR4X 1800/1100/600mV; fspiM1; check RK boot log"},
        {"start rk LPDDR4X\r", LOG_CONSOLE_POWER_START_RK, "start rk",
         "power ON; LPDDR4X 1800/1100/600mV; fspiM1; check RK boot log"},
        {"start rk LPDDR4\r", LOG_CONSOLE_POWER_START_LPDDR4, "start rk LPDDR4",
         "power ON; LPDDR4 1800/1100/1100mV; fspiM1; check RK boot log"},
        {"end rk\r", LOG_CONSOLE_POWER_END_RK, "end rk", "power OFF"},
        {"end rk force\r", LOG_CONSOLE_POWER_FORCE_OFF, "end rk force", "power OFF"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        for (unsigned fail = 0; fail < 2U; ++fail) {
            char expected[128];
            command(0, cases[i].input);
            log_console_process();
            poll();
            snprintf(expected, sizeof(expected), "\r\n[rk power] %s queued\r\n", cases[i].queued);
            expect_reply(0, expected);
            clear_outputs();
            const char *error = fail ? "busy" : NULL;
            if (cases[i].action == LOG_CONSOLE_POWER_FORCE_OFF) {
                EXPECT(log_console_take_force_off());
                log_console_complete_force_off(error);
            } else {
                EXPECT(log_console_take_power_request() == cases[i].action);
                log_console_complete_power_request(error);
            }
            log_console_process();
            poll();
            if (fail) snprintf(expected, sizeof(expected), "\r\n[rk power] %s failed: busy\r\n", cases[i].queued);
            else snprintf(expected, sizeof(expected), "\r\n[rk power] %s\r\n", cases[i].completed);
            expect_reply(0, expected);
            expect_reply(1, "");
            clear_outputs();
        }
    }
    command(0, "start rk LPDDR5\r");
    log_console_process();
    poll();
    expect_reply(0, "\r\n[rk power] use: start rk [LPDDR4|LPDDR4X]\r\n");
    clear_outputs();
    log_console_set_site_enabled(0U);
    command(0, "end rk force\r");
    log_console_process();
    poll();
    expect_reply(0, "\r\n[log] siteDisabled\r\n");
    EXPECT(!log_console_take_force_off());
    clear_outputs();
    log_console_set_site_enabled(1U);
}

void test_main(void)
{
    static uint8_t record[256], readback[512], fill[512];
    uint32_t session[2];
    gnetif.ip_addr.addr = 1;
    gnetif.flags = NETIF_FLAG_UP | NETIF_FLAG_LINK_UP;
    lwip_stats.memp[MEMP_TCP_PCB] = &pool;
    net_console_start();
    poll();
    for (unsigned i = 0; i < 2; ++i) {
        EXPECT(accept_peer && accept_peer(NULL, &peers[i], ERR_OK) == ERR_OK);
        session[i] = net_console_session(i);
        EXPECT(session[i]);
    }
    EXPECT(!accept_peer && session[0] != session[1]);
    test_sources();
    test_power_commands();
    for (unsigned round = 0; round < 45; ++round) {
        for (unsigned i = 0; i < 2; ++i) {
            size_t length = 231U + (i + round) % 26U;
            memset(record, (int)(round + i), length);
            EXPECT(rx(i, record, length) == ERR_OK);
            EXPECT(net_console_read(session[i], readback, sizeof(readback)) == length);
            EXPECT(!memcmp(record, readback, length));
            EXPECT(net_console_write(session[i], record, length, 0) == 1);
        }
        poll();
        for (unsigned i = 0; i < 2; ++i) {
            EXPECT(written[i] == 231U + (i + round) % 26U);
            for (size_t j = 0; j < written[i]; ++j) EXPECT(output[i][j] == round + i);
            written[i] = 0;
            ack(i);
        }
    }
    unsigned records = 0;
    while (net_console_write(session[0], record, sizeof(record), 1) == 1) ++records;
    EXPECT(records == 14 && net_console_dropped_bytes() == 256 && !net_console_client_dropped_bytes(1));
    EXPECT(net_console_write(session[0], record, sizeof(record), 0) == 1);
    EXPECT(net_console_write(session[1], "ok", 2, 0) == 1);
    poll();
    EXPECT(written[1] == 2 && !memcmp(output[1], "ok", 2) && written[0] <= 1024);
    ack(1);
    /* RX overflow drops just this client, and its old session cannot deliver a reply. */
    EXPECT(rx(0, fill, sizeof(fill)) == ERR_OK);
    EXPECT(rx(0, fill, 1) == ERR_ABRT && !net_console_session(0));
    EXPECT(net_console_session(1) == session[1]);
    EXPECT(net_console_write(session[0], "old", 3, 0) == -1);
    poll();
    EXPECT(accept_peer && accept_peer(NULL, &peers[0], ERR_OK) == ERR_OK);
    EXPECT(net_console_session(0) && net_console_session(0) != session[0]);
    EXPECT(!net_console_read(net_console_session(0), readback, sizeof(readback)));
    test_message("PASS: two TCP debug sessions\n");
    test_exit(0);
}
