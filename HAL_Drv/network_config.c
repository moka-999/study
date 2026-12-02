#include "network_config.h"
#include "board_network_config.h"
#include "flash_bsp.h"
#include "flash_layout.h"
#include "lwip/tcpip.h"
#include "lwip/netif.h"
#include "FreeRTOS.h"
#include "semphr.h"
#include <string.h>

extern struct netif gnetif;
extern ip4_addr_t ipaddr, netmask, gw;
extern uint8_t IP_ADDRESS[4], NETMASK_ADDRESS[4], GATEWAY_ADDRESS[4];

/* 与 B2 当前运行地址分开保存；诊断任务只读此 RAM 副本，不等待 QSPI。 */
static uint8_t s_boot_ip[4];
static int s_boot_ip_status;

void network_config_load_boot_ip(uint8_t octets[4])
{
    uint8_t stored[4];
    int result = board_boot_ip_load(stored);
    if (result == FLASH_STORE_OK) memcpy(octets, stored, sizeof(stored));
    taskENTER_CRITICAL();
    memcpy(s_boot_ip, octets, sizeof(s_boot_ip));
    s_boot_ip_status = result;
    taskEXIT_CRITICAL();
}

int network_config_save_boot_ip(const char *address)
{
    ip4_addr_t parsed;
    char canonical[16];
    /* lwIP 也接受缩写和八进制表示；控制台明确使用四段点分十进制。 */
    if (!address || !ip4addr_aton(address, &parsed) ||
        !ip4addr_ntoa_r(&parsed, canonical, sizeof(canonical)) || strcmp(address, canonical))
        return FLASH_STORE_ERR_PARAM;
    uint8_t octets[4];
    memcpy(octets, &parsed.addr, sizeof(octets));
    int result = board_boot_ip_save(octets);
    if (result == FLASH_STORE_OK) {
        taskENTER_CRITICAL();
        memcpy(s_boot_ip, octets, sizeof(s_boot_ip));
        s_boot_ip_status = result;
        taskEXIT_CRITICAL();
    }
    return result;
}

int network_config_get_boot_ip(uint8_t octets[4])
{
    taskENTER_CRITICAL();
    memcpy(octets, s_boot_ip, sizeof(s_boot_ip));
    int result = s_boot_ip_status;
    taskEXIT_CRITICAL();
    return result;
}

/* 单一TCP调用者、静态消息生命周期。已经入队后等待完成，不以超时伪报“未执行”。 */
static struct {
    ip4_addr_t ip, mask, gateway;
    SemaphoreHandle_t completed;
} s_change;

static void apply_in_tcpip(void *argument)
{
    (void)argument;
    netif_set_addr(&gnetif, &s_change.ip, &s_change.mask, &s_change.gateway);
    ipaddr = s_change.ip; netmask = s_change.mask; gw = s_change.gateway;
    memcpy(IP_ADDRESS, &s_change.ip.addr, sizeof(IP_ADDRESS));
    NETMASK_ADDRESS[0] = 255U; NETMASK_ADDRESS[1] = 255U;
    NETMASK_ADDRESS[2] = 255U; NETMASK_ADDRESS[3] = 0U;
    memset(GATEWAY_ADDRESS, 0, 4U);
    /* netif_set_addr负责ARP/IP状态通知；保持INADDR_ANY的8888监听socket。 */
    (void)xSemaphoreGive(s_change.completed);
}

int network_config_set_tester(uint8_t tester, uint8_t site)
{
    ip4_addr_t subnet;
    if (tester < 1U || tester > 21U || site < 1U || site > 8U ||
        netif_ip4_addr(&gnetif)->addr == 0U ||
        !ip4addr_aton(B1_PRODUCTION_SUBNET, &subnet) || ip4_addr4(&subnet) != 0U) return 0;
    if (!s_change.completed) s_change.completed = xSemaphoreCreateBinary();
    if (!s_change.completed) return 0;
    IP4_ADDR(&s_change.ip, ip4_addr1(&subnet), ip4_addr2(&subnet), ip4_addr3(&subnet), 10U * tester + site);
    IP4_ADDR(&s_change.mask, 255, 255, 255, 0);
    IP4_ADDR(&s_change.gateway, 0, 0, 0, 0);
    if (tcpip_try_callback(apply_in_tcpip, NULL) != ERR_OK) return 0;
    /* 协议100ms是主机观察期，不是强行取消已提交配置的期限；超时重试须幂等。 */
    return xSemaphoreTake(s_change.completed, portMAX_DELAY) == pdPASS;
}
