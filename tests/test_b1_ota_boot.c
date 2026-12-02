/* 在模拟 NOR 上中断每一次外部擦写及内部编程，重入真实 Boot 安装器。 */
#include "b1_ota.h"
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BYTES 9117U
#define WBASE 0x10000U
static uint8_t nor[0x400000], saved[sizeof(nor)], app[0x20000];
uint8_t test_factory_header[128];
static uint8_t first[128 + BYTES], second[sizeof(first)];
static int cut_at, count, writes;
static jmp_buf restart;
static void cut(void)
{
    ++writes;
    if (cut_at && ++count == cut_at) longjmp(restart, 1);
}
static int read_nor(uint32_t at, uint8_t *out, uint32_t n)
{
    assert(at >= WBASE && n <= sizeof(nor) && at - WBASE <= sizeof(nor) - n);
    memcpy(out, nor + at - WBASE, n);
    return 0;
}
static int erase_nor(uint32_t at)
{
    assert(at >= WBASE && at - WBASE <= sizeof(nor) - 4096 && !(at & 4095));
    memset(nor + at - WBASE, 255, 2048);
    cut();
    memset(nor + at - WBASE + 2048, 255, 2048);
    return 0;
}
static int write_nor(uint32_t at, const uint8_t *in, uint32_t n)
{
    assert(at >= WBASE && n <= sizeof(nor) && at - WBASE <= sizeof(nor) - n);
    uint8_t *p = nor + at - WBASE;
    for (uint32_t k = 0; k < n; k++) {
        assert((p[k] & in[k]) == in[k]);
        p[k] = in[k];
        if (k == n / 2) cut();
    }
    return 0;
}
static int read_internal(uint32_t off, uint8_t *p, uint32_t n)
{
    memcpy(p, app + off, n);
    return 0;
}
static int erase_internal(uint32_t off)
{
    assert(off == 0);
    memset(app, 255, sizeof(app) / 2);
    cut();
    memset(app + sizeof(app) / 2, 255, sizeof(app) / 2);
    return 0;
}
static int write_internal(uint32_t off, const uint8_t *in, uint32_t n)
{
    assert(off + n <= sizeof(app));
    memcpy(app + off, in, n / 2);
    cut();
    memcpy(app + off + n / 2, in + n / 2, n - n / 2);
    return 0;
}
static const ota_io_t io = {read_nor, write_nor, erase_nor};
static const b1_ota_internal_t internal = {test_factory_header, read_internal, erase_internal,
                                           write_internal};
static b1_ota_state_t status(void)
{
    b1_ota_state_t s;
    assert(!b1_ota_status(&io, &s));
    return s;
}
static void begin_finish(const uint8_t *pkg)
{
    uint8_t slot;
    assert(!b1_ota_begin(&io, pkg, &slot));
    for (uint32_t off = 0; off < BYTES; off += 1700U) {
        uint32_t n = BYTES - off;
        if (n > 1700U) n = 1700U;
        assert(!b1_ota_write(&io, slot, off, pkg + 128 + off, n));
    }
    assert(!b1_ota_finish(&io, slot));
}
static void load_file(const char *name, uint8_t *data)
{
    FILE *f = fopen(name, "rb");
    assert(f && fread(data, 1, sizeof(first), f) == sizeof(first));
    assert(fgetc(f) == EOF);
    fclose(f);
}
int main(int argc, char **argv)
{
    assert(argc == 3);
    load_file(argv[1], first);
    load_file(argv[2], second);
    memcpy(test_factory_header, first, 128);
    memcpy(app, first + 128, BYTES);
    uint8_t factory_id[32], expected_id[32];
    uint16_t factory_version[3];
    b1_ota_id(first, expected_id);
    assert(!b1_ota_factory_identity(first, first + 128, factory_id, factory_version) &&
           !memcmp(expected_id, factory_id, 32) && factory_version[0] == 1);
    assert(b1_ota_factory_identity(first, second + 128, factory_id, factory_version) < 0);
    memset(nor, 255, sizeof(nor));
    assert(!b1_ota_boot(&io, &internal) && writes == 0 && status().phase == B1_OTA_IDLE);
    uint8_t slot;
    second[66] ^= 1;
    assert(b1_ota_begin(&io, second, &slot) < 0 && writes == 0);
    second[66] ^= 1;
    assert(!b1_ota_begin(&io, second, &slot));
    assert(!b1_ota_write(&io, slot, 0, second + 128, 1800));
    assert(b1_ota_finish(&io, slot) < 0 && !b1_ota_boot(&io, &internal));
    begin_finish(second);
    assert(status().phase == B1_OTA_PENDING);
    memcpy(saved, nor, sizeof(nor));
    /* 验证出厂备份、日志换槽、擦 App 及每段编程时掉电均可重新执行。 */
    for (int target = 1; target < 150; target++) {
        memcpy(nor, saved, sizeof(nor));
        memcpy(app, first + 128, BYTES);
        cut_at = target;
        count = 0;
        int interrupted = setjmp(restart);
        if (!interrupted) assert(b1_ota_boot(&io, &internal) == 1);
        cut_at = 0;
        if (interrupted) assert(b1_ota_boot(&io, &internal) == 1);
        assert(!memcmp(app, second + 128, BYTES));
        assert(!b1_ota_confirm(&io));
        assert(status().phase == B1_OTA_CONFIRMED && status().stable == 0);
        uint16_t v[3];
        assert(!b1_ota_version(&io, status().stable, v) && v[0] == 2);
        int before = writes;
        assert(!b1_ota_boot(&io, &internal) && writes == before);
        if (!interrupted) break;
    }
    /* 同一个未确认试运行最多跳转两次，回退中断继续恢复到旧版。 */
    begin_finish(first);
    assert(b1_ota_boot(&io, &internal) == 1);
    assert(b1_ota_boot(&io, &internal) == 1);
    memcpy(saved, nor, sizeof(nor));
    for (int target = 1; target < 100; target++) {
        memcpy(nor, saved, sizeof(nor));
        memcpy(app, first + 128, BYTES);
        cut_at = target;
        count = 0;
        int interrupted = setjmp(restart);
        if (!interrupted) assert(!b1_ota_boot(&io, &internal));
        cut_at = 0;
        if (interrupted) assert(!b1_ota_boot(&io, &internal));
        assert(status().phase == B1_OTA_ROLLED_BACK && !memcmp(app, second + 128, BYTES));
        if (!interrupted) break;
    }
    /* 两份日志散列都损坏，只能由内部或外部的签名出厂镜像恢复。 */
    memcpy(saved, nor, sizeof(nor));
    nor[0x1ff000 + 139] ^= 1;
    nor[0x3ff000 + 139] ^= 1;
    assert(b1_ota_status(&io, &(b1_ota_state_t){0}) < 0);
    assert(!b1_ota_boot(&io, &internal) && !memcmp(app, first + 128, BYTES));
    assert(status().phase == B1_OTA_IDLE);
    memcpy(nor, saved, sizeof(nor));
    memset(nor + 0x1ff000, 255, 4096);
    memset(nor + 0x3ff000, 255, 4096);
    memset(app + 2000, 0, 128);
    assert(!b1_ota_boot(&io, &internal) && !memcmp(app, first + 128, BYTES));
    memcpy(nor, saved, sizeof(nor));
    nor[0x1ff000 + 139] ^= 1;
    nor[0x3ff000 + 139] ^= 1;
    nor[0x200000 + 4096 + 800] ^= 1;
    memset(app + 2000, 0, 48);
    assert(b1_ota_boot(&io, &internal) < 0);
    memcpy(nor, saved, sizeof(nor));
    memcpy(app, second + 128, BYTES);
    /* SWD 刷入另一出厂清单后，旧包的待安装状态不再触发。 */
    begin_finish(first);
    memcpy(test_factory_header, second, 128);
    int before = writes;
    assert(status().phase == B1_OTA_IDLE && !b1_ota_boot(&io, &internal) && writes == before);
    puts("PASS B1 OTA signature, partial transfer, trial, fallback, power cuts, factory epoch");
}
