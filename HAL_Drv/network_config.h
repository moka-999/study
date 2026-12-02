#ifndef NETWORK_CONFIG_H
#define NETWORK_CONFIG_H

#include <stdint.h>

/* lwIP 初始化时传入编译默认 IPv4；有效 W25 记录覆盖四个字节，供本次启动使用。 */
void network_config_load_boot_ip(uint8_t octets[4]);

/* 输入标准点分十进制。任务上下文保存并回读，下次复位生效；返回 FLASH_STORE_*。 */
int network_config_save_boot_ip(const char *address);

/* 复制当前已知的下次启动地址，返回其来源的读取状态：0 表示来自 W25。 */
int network_config_get_boot_ip(uint8_t octets[4]);

/** 只允许TCP任务在无客户端、无测试/升级时调用；1已完成，0未执行。
 * 产线网段取自 B1_PRODUCTION_SUBNET，/24，末段为 10*tester+site，网关 0.0.0.0。
 * tester 范围 1..21，site 范围 1..8。
 * 不重建lwIP、不更换MAC、不写Flash。通过tcpip线程执行netif_set_addr。
 */
int network_config_set_tester(uint8_t tester, uint8_t site);

#endif
