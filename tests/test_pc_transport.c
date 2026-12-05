#include "support/qemu_assert.h"
#include "FreeRTOS.h"
#include "task.h"
#include "app_tasks.h"
#include "pc_command.h"
#include "pc_dispatch.h"
#include "pc_result_delivery.h"
#include "pc_session.h"
#include "pc_trace.h"
#include "b1_tcp_progress.h"
#include "lwip/netif.h"
#include "lwip/sockets.h"
#include "lwip/errno.h"
#include <string.h>

enum { LISTENER = 1, CLIENT = 2, FRAME_SIZE = PC_PROTOCOL_HEADER_SIZE + 2 };
enum scenario { SPLIT, PARTIAL_TIMEOUT, PARTIAL_SEND, ACK_WRAP, ACK_STALL, SLOW_DISPATCH, SCENARIOS };
struct netif gnetif;
static TickType_t now;
static enum scenario scenario;
static unsigned sessions, replies, receives, ack_reads, acked, sent_bytes;
static int listener_open, client_open, result_pending, aborted;
static uint8_t requests[2 * FRAME_SIZE], output[FRAME_SIZE];

TickType_t xTaskGetTickCount(void)
{
    return now;
}
void vTaskDelay(TickType_t delay)
{
    now += delay;
}
void task_watchdog_progress(uint32_t id)
{
    (void)id;
}
void b2_service_poll(int connected)
{
    (void)connected;
}
int handoff_mcu_listen_allowed(void)
{
    return 1;
}
void handoff_mcu_tcp_poll(int connected, int listening)
{
    EXPECT(!(connected && listening));
}
void b1_maintenance_business_ready(void) {}
void pc_dispatch_poll(void) {}
void pc_dispatch_disconnected(void)
{
    EXPECT(client_open);
}
void pc_trace_listen_error(int error)
{
    (void)error;
    EXPECT(0);
}
void pc_trace_rx_error(int error)
{
    (void)error;
    EXPECT(0);
}
void pc_trace_connected(const uint8_t ip[4], uint16_t port)
{
    (void)ip;
    (void)port;
}
void pc_trace_rx(const pc_protocol_frame_t *frame)
{
    EXPECT(frame->command_id == PC_COMMAND_CLIENT_HEARTBEAT);
}
void pc_trace_tx(const pc_dispatch_response_t *r, uint32_t seq, size_t n, int error)
{
    (void)seq;
    EXPECT(error ? n < r->length : n == r->length);
}

void pc_trace_closed(const char *why)
{
    static const char *const reasons[] = {"peerClosed", "partialTimeout",   "sendFailed",
                                          "peerClosed", "resultAckTimeout", "peerClosed"};
    EXPECT(strcmp(why, reasons[scenario]) == 0);
    EXPECT(replies == ((scenario == SPLIT || scenario == SLOW_DISPATCH) ? 2U
                       : scenario == ACK_WRAP || scenario == ACK_STALL  ? 1U
                                                                        : 0U));
    EXPECT(acked == (scenario == ACK_WRAP));
    EXPECT(aborted == (scenario == ACK_STALL));
}

int lwip_socket(int domain, int type, int protocol)
{
    EXPECT(!listener_open && !client_open && domain == AF_INET && type == SOCK_STREAM && !protocol);
    listener_open = 1;
    return LISTENER;
}
int lwip_bind(int fd, const struct sockaddr *addr, socklen_t length)
{
    EXPECT(fd == LISTENER && length == sizeof(struct sockaddr_in));
    EXPECT(ntohs(((const struct sockaddr_in *)addr)->sin_port) == 8888);
    return 0;
}
int lwip_listen(int fd, int backlog)
{
    EXPECT(fd == LISTENER && backlog == 1);
    return 0;
}
int lwip_select(int nfds, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv)
{
    EXPECT(nfds == LISTENER + 1 && r && !w && !e && tv && listener_open && !client_open);
    return 1;
}
int lwip_accept(int fd, struct sockaddr *addr, socklen_t *length)
{
    EXPECT(fd == LISTENER && listener_open && !client_open);
    memset(addr, 0, *length);
    scenario = (enum scenario)(sessions % SCENARIOS);
    replies = receives = ack_reads = acked = sent_bytes = 0;
    result_pending = scenario == ACK_WRAP || scenario == ACK_STALL;
    aborted = 0;
    client_open = 1;
    return CLIENT;
}
int lwip_close(int fd)
{
    if (fd == LISTENER) {
        EXPECT(listener_open);
        listener_open = 0;
    } else {
        EXPECT(fd == CLIENT && client_open && !listener_open);
        client_open = 0;
        if (++sessions == 1000U) {
            test_message("PASS: 1000 TCP sessions, split/coalesced frames, partial send, cumulative ACK and timeout\n");
            test_exit(0);
        }
    }
    return 0;
}
int lwip_setsockopt(int fd, int level, int option, const void *value, socklen_t length)
{
    (void)level;
    (void)length;
    if (option == SO_LINGER && fd == CLIENT)
        aborted = ((const struct linger *)value)->l_onoff && !((const struct linger *)value)->l_linger;
    return 0;
}
int lwip_getsockopt(int fd, int level, int option, void *value, socklen_t *length)
{
    EXPECT(fd == CLIENT && level == IPPROTO_TCP && option == B1_TCP_TX_PROGRESS);
    EXPECT(*length == sizeof(b1_tcp_progress_t) && result_pending);
    b1_tcp_progress_t *p = value;
    p->next_sequence = 5U;
    p->acknowledged = (++ack_reads >= 2 && scenario == ACK_WRAP) ? 5U : UINT32_MAX - 1U;
    return 0;
}

ssize_t lwip_recv(int fd, void *dest, size_t capacity, int flags)
{
    EXPECT(fd == CLIENT && client_open && !listener_open && capacity >= sizeof(requests) && !flags);
    ++receives;
    if (scenario == ACK_WRAP) return 0;
    if (scenario == ACK_STALL || (scenario == PARTIAL_TIMEOUT && receives == 2)) {
        now += pdMS_TO_TICKS(scenario == ACK_STALL ? 30000U : 501U);
        errno = EWOULDBLOCK;
        return -1;
    }
    if (scenario == SLOW_DISPATCH) {
        if (receives == 1) {
            memcpy(dest, requests, FRAME_SIZE + 1);
            return FRAME_SIZE + 1;
        }
        if (receives == 2) {
            now += pdMS_TO_TICKS(100U);
            errno = EWOULDBLOCK;
            return -1;
        }
        if (receives == 3) {
            memcpy(dest, requests + FRAME_SIZE + 1, FRAME_SIZE - 1);
            return FRAME_SIZE - 1;
        }
        return 0;
    }
    if (receives == 1) {
        size_t n = scenario == PARTIAL_SEND ? FRAME_SIZE : FRAME_SIZE - 1;
        memcpy(dest, requests, n);
        return (ssize_t)n;
    }
    if (receives == 2) {
        memcpy(dest, requests + FRAME_SIZE - 1, FRAME_SIZE + 1);
        return FRAME_SIZE + 1;
    }
    return 0;
}
ssize_t lwip_send(int fd, const void *data, size_t size, int flags)
{
    EXPECT(fd == CLIENT && client_open && !listener_open && !flags && sent_bytes + size == FRAME_SIZE);
    if (sent_bytes && scenario == PARTIAL_SEND) {
        errno = EPIPE;
        return -1;
    }
    size_t n = sent_bytes ? size : 3U;
    memcpy(output + sent_bytes, data, n);
    sent_bytes += n;
    return (ssize_t)n;
}
static void make_reply(uint16_t command, uint32_t seq, pc_dispatch_response_t *r)
{
    r->command_id = command;
    EXPECT(!pc_protocol_build_response(command, seq, (const uint8_t *)"{}", 2, r->data, sizeof(r->data), &r->length));
}
pc_dispatch_result_t pc_dispatch_handle(const pc_protocol_frame_t *f, uint32_t seq, pc_dispatch_response_t *r)
{
    EXPECT(f->sequence == 0x12345678 && f->json_length == 2 && !memcmp(f->json, "{}", 2));
    EXPECT(seq == replies + 1);
    if (scenario == SLOW_DISPATCH) now += pdMS_TO_TICKS(650U);
    make_reply(PC_COMMAND_SERVER_HEARTBEAT, seq, r);
    return PC_DISPATCH_RESPONSE_READY;
}
int pc_dispatch_next_response(uint32_t seq, pc_dispatch_response_t *r)
{
    if (!result_pending || replies) return 0;
    make_reply(PC_COMMAND_TEST_RESULT_REPORT, seq, r);
    return 1;
}
bool pc_result_pending(void)
{
    return result_pending;
}
void pc_result_acked(void)
{
    ++acked;
    result_pending = 0;
}
void pc_dispatch_response_sent(uint16_t command)
{
    EXPECT(sent_bytes == FRAME_SIZE && output[11] == (uint8_t)command);
    EXPECT(!output[8] && !output[9] && !output[12] && !output[13] && !output[14]);
    EXPECT(output[15] == ++replies);
    sent_bytes = 0;
}

void test_main(void)
{
    uint32_t size;
    EXPECT(!pc_protocol_build_response(PC_COMMAND_CLIENT_HEARTBEAT, 0x12345678, (const uint8_t *)"{}", 2, requests,
                                       FRAME_SIZE, &size) &&
           size == FRAME_SIZE);
    memcpy(requests + size, requests, size);
    gnetif.ip_addr.addr = 1;
    StartTcpServerTask(NULL);
    EXPECT(0);
}
