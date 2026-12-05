#include "handoff_bridge.h"
#include "handoff_mcu.h"
#include "board_network_config.h"
#include "ip_guard.h"
#include "net_mux.h"
#include "pwr_ctrl.h"
#include "task_watchdog.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "lwip/tcpip.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/etharp.h"
#include <string.h>

#define HANDOFF_RX_DEPTH 8U
#define HANDOFF_TX_WAIT_MS 2500U
#define HANDOFF_TX_POLL_MS 10U

typedef struct {
    uint16_t length;
    uint8_t data[SN_ETH_MAX];
} handoff_packet_t;
static volatile uint8_t s_active;
static QueueHandle_t s_rx_queue;
static SemaphoreHandle_t s_tx_done;
static struct netif *s_netif;
static uint8_t s_mac[6];
static ip4_addr_t s_ip, s_mask, s_gateway;
static uint8_t s_saved;
static volatile uint8_t s_tx_pending;
static volatile err_t s_tx_result;
static handoff_packet_t s_tx, s_rx;

int handoff_mcu_prepare(void)
{
    s_rx_queue = xQueueCreate(HANDOFF_RX_DEPTH, sizeof(handoff_packet_t));
    s_tx_done = xSemaphoreCreateBinary();
    return s_rx_queue != NULL && s_tx_done != NULL;
}

void handoff_mcu_attach(struct netif *netif)
{
    memcpy(s_mac, netif->hwaddr, sizeof(s_mac));
    /* MCU为02开头，RK虚拟网卡为同尾部06开头；两者均为本地单播地址。 */
    s_mac[0] = 0x06U;
    handoff_eth_accept_mac(s_mac);
    s_netif = netif;
}

int handoff_bridge_attached(void)
{
    return s_netif != NULL;
}

void handoff_bridge_address(uint8_t ip[4], uint8_t mac[6])
{
    ip4_addr_t address = s_saved ? s_ip : (s_netif ? *netif_ip4_addr(s_netif) : (ip4_addr_t){0});
    memcpy(ip, &address.addr, 4U);
    memcpy(mac, s_mac, sizeof(s_mac));
}

void handoff_bridge_set_active(int active)
{
    s_active = active != 0;
}

void handoff_bridge_clear_rx(void)
{
    xQueueReset(s_rx_queue);
}

int handoff_bridge_drained(void)
{
    return !s_tx_pending && (B1_SERIAL_NET_KEEP_TCP || handoff_eth_tx_idle());
}

int handoff_bridge_withdraw(void)
{
    if (!s_netif || (!B1_SERIAL_NET_KEEP_TCP && !handoff_eth_tx_idle()) || ip4_addr_isany_val(*netif_ip4_addr(s_netif)))
        return 0;
    s_ip = *netif_ip4_addr(s_netif);
    s_mask = *netif_ip4_netmask(s_netif);
    s_gateway = *netif_ip4_gw(s_netif);
    s_saved = 1U;
    if (!B1_SERIAL_NET_KEEP_TCP) {
        ip4_addr_t zero = {0};
        etharp_cleanup_netif(s_netif);
        netif_set_addr(s_netif, &zero, &zero, &zero);
    } else if (netif_is_link_up(s_netif)) {
        /* 将上一版独占模式留下的06地址缓存更新为MCU物理MAC。 */
        (void)etharp_gratuitous(s_netif);
    }
    return 1;
}

int handoff_bridge_restore(void)
{
    if (!s_netif || !handoff_bridge_drained()) return 0;
    /* 共存只等RK的tcpip回调结束，已入ETH的pbuf由驱动持有引用；
     * 地址不变，无须等PC连续流量排空。独占模式仍须证明DMA全部发完。 */
    if (s_saved) {
        if (!B1_SERIAL_NET_KEEP_TCP) {
            etharp_cleanup_netif(s_netif);
            netif_set_addr(s_netif, &s_ip, &s_mask, &s_gateway);
            if (netif_is_link_up(s_netif)) (void)etharp_gratuitous(s_netif);
        }
        s_saved = 0U;
    }
    return 1;
}

int handoff_mcu_input(struct pbuf *p)
{
    uint8_t header[14];
    static const uint8_t broadcast[6] = {255, 255, 255, 255, 255, 255};
    if (!s_netif || p->tot_len < sizeof(header) || pbuf_copy_partial(p, header, sizeof(header), 0) != sizeof(header))
        return 0;
    int ours = memcmp(header, s_mac, 6U) == 0;
    if (B1_SERIAL_NET_KEEP_TCP) {
        if (!s_active || pwr_ctrl_get_state() != PWR_CTRL_STATE_ON) {
            /* 旧ARP缓存仍可能指向06；关闭RK分流后PC也能直接使用现有连接。 */
            return ours && pbuf_take(p, s_netif->hwaddr, sizeof(s_mac)) != ERR_OK;
        }
        if (p->tot_len > SN_ETH_MAX) return 1;
        s_rx.length = p->tot_len;
        if (pbuf_copy_partial(p, s_rx.data, p->tot_len, 0) != p->tot_len) return 1;
        net_mux_rx_t route = net_mux_rx(s_rx.data, s_rx.length, s_netif->hwaddr, s_mac, (const uint8_t *)&s_ip.addr,
                                        B1_PC_TCP_PORT, B1_DEBUG_TCP_PORT);
        if (route == NET_MUX_RK || route == NET_MUX_BOTH) {
            taskENTER_CRITICAL();
            if (s_active) (void)xQueueSend(s_rx_queue, &s_rx, 0U);
            taskEXIT_CRITICAL();
        }
        if (route == NET_MUX_DROP || route == NET_MUX_RK) return 1;
        /* 仅改以太网头，不改变TCP字节、序号或校验和；原pbuf仍交给lwIP。 */
        return ours && pbuf_take(p, s_netif->hwaddr, sizeof(s_mac)) != ERR_OK;
    }
    int bcast = memcmp(header, broadcast, 6U) == 0;
    int mcast = header[0] == 1U && header[1] == 0U && header[2] == 0x5EU && header[3] < 0x80U;
    if (!ours && !bcast && !mcast) return 0;
    if (!s_active || pwr_ctrl_get_state() != PWR_CTRL_STATE_ON || p->tot_len > SN_ETH_MAX) return ours;
    s_rx.length = p->tot_len;
    if (pbuf_copy_partial(p, s_rx.data, p->tot_len, 0) != p->tot_len ||
        !sn_ip_guard_rx(s_rx.data, s_rx.length, s_mac, (const uint8_t *)&s_ip.addr))
        return ours;
    taskENTER_CRITICAL();
    if (s_active) (void)xQueueSend(s_rx_queue, &s_rx, 0U);
    taskEXIT_CRITICAL();
    return ours;
}

/* 仅tcpip线程触碰linkoutput；关闭bridge后，已经排队但尚未发出的包直接丢弃。 */
static void transmit_callback(void *unused)
{
    struct pbuf *p = NULL;
    err_t result = ERR_IF;
    (void)unused;
    if (s_active && s_netif && netif_is_link_up(s_netif) && pwr_ctrl_get_state() == PWR_CTRL_STATE_ON) {
        p = pbuf_alloc(PBUF_RAW, s_tx.length, PBUF_RAM);
        result = p ? pbuf_take(p, s_tx.data, s_tx.length) : ERR_MEM;
        if (result == ERR_OK) result = s_netif->linkoutput(s_netif, p);
        if (p) pbuf_free(p);
    }
    taskENTER_CRITICAL();
    s_tx_result = result;
    s_tx_pending = 0U;
    (void)xSemaphoreGive(s_tx_done);
    taskEXIT_CRITICAL();
}

uint8_t handoff_bridge_transmit(const sn_frame_t *q)
{
    if (!s_active || !s_netif || !netif_is_link_up(s_netif) || s_tx_pending) return SN_NOT_READY;
    if (!sn_ip_guard_tx(q->data, q->length, s_mac, (const uint8_t *)&s_ip.addr)) return SN_INVALID;
    (void)xSemaphoreTake(s_tx_done, 0U);
    memcpy(s_tx.data, q->data, q->length);
    s_tx.length = q->length;
    if (B1_SERIAL_NET_KEEP_TCP) {
        net_mux_tx_t route = net_mux_tx(s_tx.data, s_tx.length, s_netif->hwaddr, s_mac, (const uint8_t *)&s_ip.addr,
                                        B1_PC_TCP_PORT, B1_DEBUG_TCP_PORT);
        if (route == NET_MUX_SUPPRESS) return SN_OK;
        if (route != NET_MUX_SEND) return SN_INVALID;
    }
    s_tx_pending = 1U;
    if (tcpip_try_callback(transmit_callback, NULL) != ERR_OK) {
        s_tx_pending = 0U;
        return SN_IO_ERROR;
    }
    /* 有界等待期间仍推进RK健康标志；超时保留callback对缓冲的所有权。 */
    for (unsigned elapsed = 0U; elapsed < HANDOFF_TX_WAIT_MS; elapsed += HANDOFF_TX_POLL_MS) {
        if (xSemaphoreTake(s_tx_done, pdMS_TO_TICKS(HANDOFF_TX_POLL_MS)) == pdTRUE)
            return s_tx_result == ERR_OK ? SN_OK : SN_IO_ERROR;
        task_watchdog_progress(TASK_WATCHDOG_RK);
    }
    return SN_IO_ERROR;
}

void handoff_bridge_hello(sn_frame_t *r)
{
    memcpy(r->data + SN_HELLO_MAC_OFFSET, s_mac, sizeof(s_mac));
    r->data[SN_HELLO_LINK_OFFSET] = netif_is_link_up(s_netif) ? 1U : 0U;
    r->data[SN_HELLO_MTU_OFFSET] = (uint8_t)SN_MTU;
    r->data[SN_HELLO_MTU_OFFSET + 1U] = (uint8_t)(SN_MTU >> 8);
    memcpy(r->data + SN_HELLO_IP_OFFSET, &s_ip.addr, 4U);
    memcpy(r->data + SN_HELLO_MASK_OFFSET, &s_mask.addr, 4U);
    memcpy(r->data + SN_HELLO_GATEWAY_OFFSET, &s_gateway.addr, 4U);
    r->length = SN_HELLO_INFO_SIZE;
}

void handoff_bridge_poll(sn_frame_t *r)
{
    static handoff_packet_t packet;
    r->status = s_active && netif_is_link_up(s_netif) ? SN_EMPTY : SN_NOT_READY;
    if (r->status == SN_EMPTY && xQueueReceive(s_rx_queue, &packet, 0U) == pdTRUE) {
        r->length = packet.length;
        memcpy(r->data, packet.data, packet.length);
        r->status = SN_OK;
    }
}
