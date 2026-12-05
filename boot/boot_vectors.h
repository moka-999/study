#ifndef BOOT_VECTORS_H
#define BOOT_VECTORS_H
#include "b1_ota.h"
#define BOOT_APP_BASE B1_OTA_APP_BASE
/* 返回1表示栈在DTCM且8字节对齐、Thumb入口在App区；不代表镜像CRC认证。 */
static inline int boot_app_vectors_valid(uint32_t stack, uint32_t entry)
{
    return b1_app_vectors_valid(stack, entry, B1_OTA_MAX_BYTES);
}
#endif
