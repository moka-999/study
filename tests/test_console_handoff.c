#include "support/qemu_assert.h"
#include "console_input.h"
#include "handoff_bridge.h"
#include "handoff_mcu.h"
#include "byte_ring.h"
#include "board_network_config.h"
#include "pwr_ctrl_state.h"
#include "FreeRTOS.h"
#include "queue.h"
#include "lwip/netif.h"
#include "lwip/etharp.h"
#include <string.h>

static void test_console(void)
{
    console_input_t serial = {0}, tcp = {0};
    uint8_t out[64] = {0};
    size_t count = 0;
    const char *line;
    const char *cmd = "log rk";
    for (size_t i = 0; cmd[i]; ++i) EXPECT(!console_input_feed(&serial, 0, cmd[i], NULL, NULL));
    EXPECT(!console_input_feed(&tcp, 0, 'a', NULL, NULL));
    EXPECT(!strcmp(console_input_feed(&serial, 0, '\r', NULL, NULL), cmd));
    console_input_select_rk(&serial);
    EXPECT(!console_input_feed(&serial, 1, '\n', out, &count));
    EXPECT(!strcmp(console_input_feed(&tcp, 0, '\n', NULL, NULL), "a"));
    const char *raw = "log mx\rlo\003log mcx\r";
    const char *expected = "log mx\r\003log mcx\r";
    for (; *raw; ++raw) EXPECT(!console_input_feed(&serial, 1, *raw, out, &count));
    EXPECT(count == strlen(expected) && !memcmp(out, expected, count));
    const char *escape = "log mc\bcu";
    for (; *escape; ++escape) EXPECT(!console_input_feed(&serial, 1, *escape, out, &count));
    EXPECT(!strcmp(console_input_feed(&serial, 1, '\r', out, &count), "log mcu"));
    EXPECT(!console_input_feed(&serial, 0, '\n', out, &count));
    EXPECT(count == strlen(expected));
    for (int i = 0; i < 32; ++i) EXPECT(!console_input_feed(&tcp, 0, 'x', NULL, NULL));
    line = console_input_feed(&tcp, 0, '\n', NULL, NULL);
    EXPECT(line && !*line);
    EXPECT(!console_input_feed(&tcp, 0, 's', NULL, NULL));
    console_input_gap(&tcp);
    EXPECT(!console_input_feed(&tcp, 0, 't', NULL, NULL));
    EXPECT(!strcmp(console_input_feed(&tcp, 0, '\n', NULL, NULL), ""));
    EXPECT(!console_input_feed(&tcp, 0, 's', NULL, NULL));
    EXPECT(!strcmp(console_input_feed(&tcp, 0, '\n', NULL, NULL), "s"));
}

static void test_ring(void)
{
    uint8_t ring[13], source[13], result[13];
    for (size_t i = 0; i < sizeof(source); ++i) source[i] = (uint8_t)(i + 1U);
    for (size_t head = 0; head < sizeof(ring); ++head) {
        for (size_t count = 0; count <= sizeof(ring); ++count) {
            memset(ring, 0, sizeof(ring));
            byte_ring_write(ring, sizeof(ring), head, source, count);
            for (size_t i = 0; i < sizeof(ring); ++i)
                EXPECT(ring[(head + i) % sizeof(ring)] == (i < count ? source[i] : 0));
            byte_ring_read(ring, sizeof(ring), head, result, count);
            EXPECT(!memcmp(result, source, count));
        }
    }
}

static unsigned calls;
static void respond(void *ctx, const sn_frame_t *q, sn_frame_t *r)
{
    (void)ctx;
    ++calls;
    r->status = SN_OK;
    r->data[0] = q->op;
    r->length = 1;
}

static void test_serial_net(void)
{
    static sn_parser_t parser;
    static sn_frame_t q, reply;
    static sn_server_t server;
    static uint8_t wire[SN_WIRE_MAX];
    static const uint16_t sizes[] = {0, 1, 253, 254, 255, SN_ETH_MAX};
    /* Independent wire CRCs for little-endian headers, IEEE CRC32 and standard COBS. */
    static const uint32_t wire_crc[] = {0x75ec6b96U, 0x68826ca9U, 0xd3d4c356U, 0xdf20cf5aU, 0xa72ebef0U, 0x037a8499U};
    q.op = SN_SEND;
    q.session = 0x11223344U;
    q.sequence = 0x11220001U;
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        q.length = sizes[i];
        for (unsigned j = 0; j < q.length; ++j) q.data[j] = (uint8_t)(1U + j % 255U);
        uint16_t n = sn_pack(&q, wire, sizeof(wire));
        EXPECT(n && sn_crc32(wire, n) == wire_crc[i]);
        for (unsigned j = 0; j < n; ++j) EXPECT(sn_feed(&parser, wire[j], &reply) == (j + 1U == n));
        EXPECT(reply.length == q.length && reply.session == q.session && reply.sequence == q.sequence &&
               reply.op == q.op && !memcmp(reply.data, q.data, q.length));
    }
    q.op = SN_HELLO;
    q.length = 0;
    EXPECT(sn_server_handle(&server, &q, &reply, respond, NULL) == 1);
    ++q.sequence;
    q.op = SN_SEND;
    q.length = 2;
    EXPECT(sn_server_handle(&server, &q, &reply, respond, NULL) == 1);
    reply.data[0] = 0;
    EXPECT(sn_server_handle(&server, &q, &reply, respond, NULL) == 0 && calls == 2 && reply.data[0] == SN_SEND &&
           reply.length == 1);
    q.sequence += 4;
    q.op = SN_RELEASE;
    q.length = 0;
    EXPECT(sn_server_handle(&server, &q, &reply, respond, NULL) == 1 && calls == 3);
}

static struct netif iface;
static uint8_t virtual_mac[6], packet[2 + SN_ETH_MAX];
static unsigned queue_count, queue_creates, arp_requests;
static int tx_idle = 1;
static pwr_ctrl_state_t power = PWR_CTRL_STATE_ON;
static uint8_t queue_handle, semaphore_handle;

void handoff_eth_accept_mac(const uint8_t mac[6])
{
    memcpy(virtual_mac, mac, 6);
}
int handoff_eth_tx_idle(void)
{
    return tx_idle;
}
pwr_ctrl_state_t pwr_ctrl_get_state(void)
{
    return power;
}
void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}

QueueHandle_t xQueueGenericCreate(UBaseType_t length, UBaseType_t size, uint8_t type)
{
    (void)type;
    ++queue_creates;
    EXPECT((size == sizeof(packet) && length == 8) || (!size && length == 1));
    return (QueueHandle_t)(size ? &queue_handle : &semaphore_handle);
}
BaseType_t xQueueGenericSend(QueueHandle_t q, const void *item, TickType_t wait, BaseType_t position)
{
    (void)position;
    EXPECT(q == (QueueHandle_t)&queue_handle && !wait && !queue_count);
    memcpy(packet, item, sizeof(packet));
    ++queue_count;
    return pdTRUE;
}
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait)
{
    EXPECT(q == (QueueHandle_t)&queue_handle && !wait);
    if (!queue_count) return pdFALSE;
    memcpy(item, packet, sizeof(packet));
    --queue_count;
    return pdTRUE;
}
void netif_set_addr(struct netif *n, const ip4_addr_t *ip, const ip4_addr_t *mask, const ip4_addr_t *gw)
{
    n->ip_addr = *ip;
    n->netmask = *mask;
    n->gw = *gw;
}
void etharp_cleanup_netif(struct netif *n)
{
    EXPECT(n == &iface);
}
err_t etharp_request(struct netif *n, const ip4_addr_t *ip)
{
    EXPECT(n == &iface && ip->addr);
    ++arp_requests;
    return ERR_OK;
}
u16_t pbuf_copy_partial(const struct pbuf *p, void *dest, u16_t len, u16_t offset)
{
    EXPECT(offset + len <= p->len);
    memcpy(dest, (uint8_t *)p->payload + offset, len);
    return len;
}
err_t pbuf_take(struct pbuf *p, const void *data, u16_t len)
{
    EXPECT(len <= p->len);
    memcpy(p->payload, data, len);
    return ERR_OK;
}

static void test_bridge(void)
{
    const uint8_t address[4] = {192, 168, 1, 209};
    const uint8_t mac[6] = {2, 3, 4, 5, 6, 7};
    uint8_t frame[54] = {0}, ip[4], rk_mac[6];
    static sn_frame_t reply;
    struct pbuf p = {.payload = frame, .len = sizeof(frame), .tot_len = sizeof(frame)};
    memcpy(iface.hwaddr, mac, sizeof(mac));
    memcpy(&iface.ip_addr, address, 4);
    iface.flags = NETIF_FLAG_LINK_UP;
    EXPECT(handoff_mcu_prepare() && queue_creates == 2);
    EXPECT(!handoff_bridge_attached());
    handoff_mcu_attach(&iface);
    EXPECT(handoff_bridge_attached() && virtual_mac[0] == 6 && !memcmp(virtual_mac + 1, mac + 1, 5));
    tx_idle = 0;
    EXPECT(handoff_bridge_drained() == B1_SERIAL_NET_KEEP_TCP);
    if (!B1_SERIAL_NET_KEEP_TCP) EXPECT(!handoff_bridge_withdraw());
    tx_idle = 1;
    EXPECT(handoff_bridge_withdraw());
    EXPECT(!!iface.ip_addr.addr == B1_SERIAL_NET_KEEP_TCP);
    handoff_bridge_address(ip, rk_mac);
    EXPECT(!memcmp(address, ip, 4) && !memcmp(virtual_mac, rk_mac, 6));
    handoff_bridge_hello(&reply);
    EXPECT(reply.length == SN_HELLO_INFO_SIZE && reply.data[SN_HELLO_LINK_OFFSET] == 1 &&
           !memcmp(reply.data + SN_HELLO_IP_OFFSET, address, 4) && !memcmp(reply.data, rk_mac, 6));
    handoff_bridge_set_active(1);
    frame[12] = 8;
    frame[14] = 0x45;
    frame[17] = 40;
    frame[23] = 6;
    frame[46] = 0x50;
    memcpy(frame + 30, address, 4);
    for (unsigned port = 8888; port <= 8891; ++port) {
        memcpy(frame, rk_mac, 6);
        frame[36] = (uint8_t)(port >> 8);
        frame[37] = (uint8_t)port;
        int delegated = !B1_SERIAL_NET_KEEP_TCP || port == 8891;
        EXPECT(handoff_mcu_input(&p) == delegated);
        EXPECT(queue_count == (unsigned)delegated);
        EXPECT(!memcmp(frame, delegated ? rk_mac : mac, 6));
        handoff_bridge_poll(&reply);
        EXPECT(reply.status == (delegated ? SN_OK : SN_EMPTY));
        if (delegated) EXPECT(reply.length == sizeof(frame) && !memcmp(reply.data, frame, sizeof(frame)));
    }
    handoff_bridge_set_active(0);
    handoff_bridge_poll(&reply);
    EXPECT(reply.status == SN_NOT_READY && handoff_bridge_restore() && arp_requests == 1);
    EXPECT(!memcmp(&iface.ip_addr, address, 4));
}

void test_main(void)
{
    test_ring();
    test_console();
    test_serial_net();
    test_bridge();
    test_message("PASS: console and handoff\n");
    test_exit(0);
}
