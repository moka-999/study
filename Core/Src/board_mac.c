#include "board_identity.h"

/* 两种镜像均按 UID 寄存器 0、1、2 及各字的小端顺序导出同一个板卡地址。 */
void board_mac_from_uid(const uint32_t uid[3], uint8_t mac[6])
{
    uint64_t hash = UINT64_C(1469598103934665603);

    if (!uid || !mac) return;
    for (uint8_t word = 0; word < 3; word++) {
        for (uint8_t byte = 0; byte < 4; byte++) {
            hash ^= (uint8_t)(uid[word] >> (byte * 8));
            hash *= UINT64_C(1099511628211);
        }
    }

    mac[0] = 0x02; /* 本地管理的单播MAC，不使用广播或组播地址。 */
    for (uint8_t i = 1; i < 6; i++) mac[i] = (uint8_t)(hash >> ((i - 1) * 8));
}
