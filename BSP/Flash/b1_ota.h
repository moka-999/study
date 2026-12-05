#ifndef B1_OTA_H
#define B1_OTA_H
#include <stdint.h>

#define B1_OTA_HEADER_BYTES 128U
#define B1_OTA_APP_BASE UINT32_C(0x08020000)
#define B1_OTA_MAX_BYTES UINT32_C(0x1E0000)
#define B1_OTA_FACTORY_HEADER (B1_OTA_APP_BASE - B1_OTA_HEADER_BYTES)
#define B1_APP_VECTOR_BYTES 664U
#define B1_INTERNAL_SECTOR_BYTES 0x20000U
#define B1_OTA_NONE 2U

/* Thumb 入口需落在已提供的 App 镜像内，且容得下完整的第一个半字。 */
static inline int b1_app_vectors_valid(uint32_t stack, uint32_t entry, uint32_t bytes)
{
    return stack > 0x20000000U && stack <= 0x20020000U && stack % 8U == 0U && bytes <= B1_OTA_MAX_BYTES &&
           (entry & 1U) != 0U && entry >= B1_OTA_APP_BASE + B1_APP_VECTOR_BYTES && entry < B1_OTA_APP_BASE + bytes;
}

/* read/write/erase 返回 0 为成功。write 只编程已擦除位置，erase 对齐单个 4 KiB 扇区。
 * App 的调用者在整个事务期间持有 W25 互斥锁。Boot 没有并发写者。 */
typedef struct {
    int (*read)(uint32_t, uint8_t *, uint32_t);
    int (*write)(uint32_t, const uint8_t *, uint32_t);
    int (*erase)(uint32_t);
} ota_io_t;

enum {
    B1_OTA_IDLE,
    B1_OTA_PENDING,
    B1_OTA_TRIAL,
    B1_OTA_CONFIRMED,
    B1_OTA_ROLLED_BACK,
    B1_OTA_RESTORING
};
typedef struct {
    uint8_t phase, stable, candidate, trials;
    uint8_t candidate_id[32], stable_id[32];
} b1_ota_state_t;

void b1_ota_id(const uint8_t header[B1_OTA_HEADER_BYTES], uint8_t id[32]);
uint32_t b1_ota_size(const uint8_t header[B1_OTA_HEADER_BYTES]);
int b1_ota_status(const ota_io_t *io, b1_ota_state_t *state);
/* 返回已登记镜像的主、次、修订号；没有对应有效槽时返回负数。 */
int b1_ota_factory_identity(const uint8_t header[128], const uint8_t *app, uint8_t id[32],
                            uint16_t version[3]);
int b1_ota_version(const ota_io_t *io, uint8_t slot, uint16_t out[3]);
int b1_ota_begin(const ota_io_t *io, const uint8_t header[B1_OTA_HEADER_BYTES], uint8_t *slot);
/* 调用者只传当前会话中顺序、无间隔的载荷数据，offset=0 对应 App 向量。 */
int b1_ota_write(const ota_io_t *io, uint8_t slot, uint32_t offset, const uint8_t *data, uint32_t size);
int b1_ota_finish(const ota_io_t *io, uint8_t slot);
int b1_ota_confirm(const ota_io_t *io);

/* Boot 使用单 App 固定目标。安装、回退均从头擦写，可在掉电后重复进入。 */
typedef struct {
    const uint8_t *factory_header;
    int (*read)(uint32_t app_offset, uint8_t *data, uint32_t bytes);
    int (*erase)(uint32_t app_offset);
    int (*write)(uint32_t app_offset, const uint8_t *data, uint32_t bytes);
} b1_ota_internal_t;
/* 0：正常启动；1：启动受看门狗监护的试运行；负数：安装或恢复未安全完成。 */
int b1_ota_boot(const ota_io_t *io, const b1_ota_internal_t *internal);
#endif
