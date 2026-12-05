/* B1 单 App 升级：记录和包均限于 W25 的 4 MiB 升级区。 */
#include "b1_ota.h"
#include "flash_layout.h"
#include "b1_ota_public_key.h"
#include "sha256.h"
#include "uECC.h"
#include <string.h>

#define SLOT_BYTES (FLASH_LAYOUT_RESERVED_FIRMWARE_SIZE / 2U)
#define JOURNAL_MAGIC UINT32_C(0x314A3142)
#define TRIAL_LIMIT 2U
static const uint8_t public_key[64] = B1_OTA_PUBLIC_KEY_BYTES;
static uint32_t base(unsigned slot) { return FLASH_LAYOUT_RESERVED_FIRMWARE_BASE + slot * SLOT_BYTES; }
_Static_assert(B1_OTA_MAX_BYTES + 2U * FLASH_LAYOUT_SECTOR_SIZE <= SLOT_BYTES, "升级包不得越过日志扇区");

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void digest(const uint8_t *p, uint32_t n, uint8_t out[32])
{
    SHA256_CTX sha;
    sha256_init(&sha);
    sha256_update(&sha, p, n);
    sha256_final(&sha, out);
}

void b1_ota_id(const uint8_t h[128], uint8_t id[32]) { digest(h, 64U, id); }
uint32_t b1_ota_size(const uint8_t h[128]) { return get32(h + 12); }

static int header_ok(const uint8_t *h)
{
    static const uint8_t prefix[] = {'B', '1', 'U', 'P', 1, 0, 128, 0};
    static const uint8_t target[10] = "b1-h743";
    uint8_t id[32];
    if (memcmp(h, prefix, sizeof(prefix)) || get32(h + 8) != B1_OTA_APP_BASE || b1_ota_size(h) < B1_APP_VECTOR_BYTES ||
        b1_ota_size(h) > B1_OTA_MAX_BYTES || memcmp(h + 22, target, sizeof(target)))
        return 0;
    b1_ota_id(h, id);
    return uECC_verify(public_key, id, sizeof(id), h + 64, uECC_secp256r1());
}

typedef struct {
    uint32_t magic, generation;
    b1_ota_state_t state;
    uint8_t factory_epoch[32];
    uint8_t checksum[32];
} journal_t;

/* W25 的日志跨版本保存，已有两份记录按这组固定偏移计算摘要。 */
_Static_assert(sizeof(b1_ota_state_t) == 68U && offsetof(journal_t, factory_epoch) == 76U &&
                   offsetof(journal_t, checksum) == 108U && sizeof(journal_t) == 140U,
               "B1 OTA journal ABI");

/* 合并镜像 SWD 重刷后，应忽略上一次出厂镜像留下的待安装记录。网络升级从不改此清单。 */
#ifdef B1_OTA_HOST_TEST
extern uint8_t test_factory_header[128];
#define FACTORY_EPOCH (test_factory_header + 32U)
#else
#define FACTORY_EPOCH ((const uint8_t *)(B1_OTA_FACTORY_HEADER + 32U))
#endif

static uint32_t journal_address(unsigned copy)
{
    return base(copy) + SLOT_BYTES - FLASH_LAYOUT_SECTOR_SIZE;
}

/* 有效记录再旧也优先于断写的新记录。两份无本格式时建立初始空态。 */
static int journal_read(const ota_io_t *io, journal_t *latest, unsigned *copy)
{
    memset(latest, 0, sizeof(*latest));
    latest->state.stable = latest->state.candidate = B1_OTA_NONE;
    *copy = 1U;
    int damaged = 0;
    for (unsigned i = 0; i < 2U; i++) {
        journal_t j;
        if (io->read(journal_address(i), (uint8_t *)&j, sizeof(j))) return -1;
        const uint8_t *raw = (const uint8_t *)&j;
        unsigned used = 0;
        while (used < sizeof(j) && raw[used] == 0xFFU)
            ++used;
        if (used == sizeof(j)) continue;
        uint8_t hash[32];
        digest(raw, offsetof(journal_t, checksum), hash);
        if (j.magic != JOURNAL_MAGIC || memcmp(hash, j.checksum, 32)) {
            damaged = 1;
            continue;
        }
        if (memcmp(j.factory_epoch, FACTORY_EPOCH, 32)) continue;
        if (j.state.phase > B1_OTA_RESTORING || j.state.stable > B1_OTA_NONE ||
            j.state.candidate > B1_OTA_NONE ||
            (j.state.candidate == B1_OTA_NONE && j.state.phase != B1_OTA_IDLE)) {
            damaged = 1;
            continue;
        }
        if (latest->magic == 0U || (int32_t)(j.generation - latest->generation) > 0) {
            *latest = j;
            *copy = i;
        }
    }
    return damaged && latest->magic == 0U ? -2 : 0;
}

static int append_record(const ota_io_t *io, journal_t *next, unsigned copy)
{
    journal_t check;
    next->magic = JOURNAL_MAGIC;
    ++next->generation;
    memcpy(next->factory_epoch, FACTORY_EPOCH, sizeof(next->factory_epoch));
    digest((const uint8_t *)next, offsetof(journal_t, checksum), next->checksum);
    uint32_t addr = journal_address(copy ^ 1U);
    if (io->erase(addr) || io->write(addr, (const uint8_t *)next, sizeof(*next)) ||
        io->read(addr, (uint8_t *)&check, sizeof(check)) || memcmp(next, &check, sizeof(check)))
        return -1;
    return 0;
}

static int record(const ota_io_t *io, const b1_ota_state_t *state)
{
    journal_t j;
    unsigned copy;
    if (journal_read(io, &j, &copy)) return -1;
    j.state = *state;
    return append_record(io, &j, copy);
}

int b1_ota_status(const ota_io_t *io, b1_ota_state_t *state)
{
    journal_t j;
    unsigned copy;
    int rc = journal_read(io, &j, &copy);
    if (rc) return rc;
    *state = j.state;
    return 0;
}

static void header_version(const uint8_t h[128], uint16_t out[3])
{
    for (unsigned i = 0; i < 3U; i++)
        out[i] = (uint16_t)((uint16_t)h[16 + 2 * i] | ((uint16_t)h[17 + 2 * i] << 8));
}

int b1_ota_version(const ota_io_t *io, uint8_t slot, uint16_t out[3])
{
    uint8_t h[128], id[32];
    b1_ota_state_t s;
    if (slot > 1U || b1_ota_status(io, &s) || (slot != s.candidate && slot != s.stable) ||
        io->read(base(slot), h, sizeof(h)))
        return -1;
    b1_ota_id(h, id);
    if (memcmp(id, slot == s.stable ? s.stable_id : s.candidate_id, 32)) return -1;
    header_version(h, out);
    return 0;
}

static int can_upload(const b1_ota_state_t *state)
{
    return state->phase == B1_OTA_IDLE || state->phase == B1_OTA_CONFIRMED || state->phase == B1_OTA_ROLLED_BACK;
}

int b1_ota_begin(const ota_io_t *io, const uint8_t header[128], uint8_t *slot)
{
    b1_ota_state_t s;
    if (!header_ok(header) || b1_ota_status(io, &s) || !can_upload(&s)) return -1;
    *slot = s.stable == 0U ? 1U : 0U;
    return io->erase(base(*slot)) || io->write(base(*slot), header, 128U) ? -1 : 0;
}

int b1_ota_write(const ota_io_t *io, uint8_t slot, uint32_t offset, const uint8_t *data, uint32_t size)
{
    if (slot > 1U || size == 0 || offset > B1_OTA_MAX_BYTES || size > B1_OTA_MAX_BYTES - offset)
        return -1;
    while (size > 0) {
        uint32_t pos = base(slot) + FLASH_LAYOUT_SECTOR_SIZE + offset;
        uint32_t room = FLASH_LAYOUT_SECTOR_SIZE - (offset % FLASH_LAYOUT_SECTOR_SIZE);
        uint32_t n = size < room ? size : room;
        if ((offset % FLASH_LAYOUT_SECTOR_SIZE == 0U && io->erase(pos)) || io->write(pos, data, n)) return -1;
        data += n;
        offset += n;
        size -= n;
    }
    return 0;
}

static int vectors_ok(const uint8_t *data, uint32_t size)
{
    return b1_app_vectors_valid(get32(data), get32(data + 4), size);
}

int b1_ota_factory_identity(const uint8_t h[128], const uint8_t *app, uint8_t id[32],
                            uint16_t version[3])
{
    uint8_t sum[32];
    if (!header_ok(h) || !vectors_ok(app, b1_ota_size(h))) return -1;
    digest(app, b1_ota_size(h), sum);
    if (memcmp(sum, h + 32, sizeof(sum))) return -1;
    b1_ota_id(h, id);
    header_version(h, version);
    return 0;
}

/* 通过 NOR 或内部 Flash 的读回调检查同一镜像；出厂备份在哈希的同时逐块写入空闲槽。 */
static int inspect_image(const ota_io_t *io, int (*read)(uint32_t, uint8_t *, uint32_t), uint32_t address,
                         const uint8_t header[128], uint8_t copy_slot)
{
    uint8_t buf[512], sum[32];
    SHA256_CTX sha;
    uint32_t total = b1_ota_size(header);
    sha256_init(&sha);
    for (uint32_t off = 0; off < total; off += sizeof(buf)) {
        uint32_t n = total - off;
        if (n > sizeof(buf)) n = sizeof(buf);
        if (read(address + off, buf, n) || (off == 0U && !vectors_ok(buf, total))) return -1;
        sha256_update(&sha, buf, n);
        if (copy_slot < B1_OTA_NONE && b1_ota_write(io, copy_slot, off, buf, n)) return -1;
    }
    sha256_final(&sha, sum);
    return memcmp(sum, header + 32U, sizeof(sum)) ? -1 : 0;
}

static int verify(const ota_io_t *io, uint8_t slot, uint8_t header[128])
{
    if (slot >= B1_OTA_NONE || io->read(base(slot), header, B1_OTA_HEADER_BYTES) || !header_ok(header)) return -1;
    return inspect_image(io, io->read, base(slot) + FLASH_LAYOUT_SECTOR_SIZE, header, B1_OTA_NONE);
}

int b1_ota_finish(const ota_io_t *io, uint8_t slot)
{
    uint8_t h[128];
    journal_t j;
    unsigned copy;
    if (journal_read(io, &j, &copy) || !can_upload(&j.state) || slot == j.state.stable || verify(io, slot, h))
        return -1;
    j.state.phase = B1_OTA_PENDING;
    j.state.candidate = slot;
    j.state.trials = 0;
    b1_ota_id(h, j.state.candidate_id);
    return append_record(io, &j, copy);
}

int b1_ota_confirm(const ota_io_t *io)
{
    journal_t j;
    unsigned copy;
    if (journal_read(io, &j, &copy)) return -1;
    if (j.state.phase != B1_OTA_TRIAL) return 0;
    j.state.stable = j.state.candidate;
    memcpy(j.state.stable_id, j.state.candidate_id, sizeof(j.state.stable_id));
    j.state.phase = B1_OTA_CONFIRMED;
    return append_record(io, &j, copy);
}

static int seed_factory(const ota_io_t *io, const b1_ota_internal_t *in, b1_ota_state_t *s)
{
    const uint8_t *h = in->factory_header;
    uint8_t verify_h[128], slot = s->candidate ^ 1U;
    if (!header_ok(h)) return -1;
    if (io->erase(base(slot)) || io->write(base(slot), h, 128U) || inspect_image(io, in->read, 0U, h, slot) ||
        verify(io, slot, verify_h))
        return -1;
    s->stable = slot;
    b1_ota_id(verify_h, s->stable_id);
    return record(io, s);
}

static int install(const ota_io_t *io, const b1_ota_internal_t *in, uint8_t slot, const uint8_t id[32])
{
    uint8_t h[128], sum[32], buf[512];
    if (verify(io, slot, h)) return -1;
    b1_ota_id(h, sum);
    if (memcmp(id, sum, 32)) return -1;
    uint32_t n = b1_ota_size(h);
    for (uint32_t off = 0; off < n; off += sizeof(buf)) {
        uint32_t len = n - off;
        if (len > sizeof(buf)) len = sizeof(buf);
        if ((off % B1_INTERNAL_SECTOR_BYTES == 0 && in->erase(off)) ||
            io->read(base(slot) + FLASH_LAYOUT_SECTOR_SIZE + off, buf, len) || in->write(off, buf, len))
            return -1;
    }
    return inspect_image(io, in->read, 0U, h, B1_OTA_NONE);
}

/* 两份日志都无法校验时，仅可依据本次 SWD 随 Boot 固化的签名恢复，不猜哪一个槽已确认。 */
static int recover_factory(const ota_io_t *io, const b1_ota_internal_t *in)
{
    const uint8_t *factory = in->factory_header;
    if (!header_ok(factory)) return -1;
    b1_ota_state_t s = {.phase = B1_OTA_IDLE, .stable = B1_OTA_NONE, .candidate = B1_OTA_NONE};
    uint8_t id[32], h[128];
    b1_ota_id(factory, id);
    int internal_ok = inspect_image(io, in->read, 0U, factory, B1_OTA_NONE) == 0;
    for (uint8_t slot = 0; slot < 2U; ++slot) {
        if (io->read(base(slot), h, sizeof(h))) return -1;
        if (memcmp(h, factory, 64U) || verify(io, slot, h)) continue;
        if (!internal_ok && install(io, in, slot, id)) return -1;
        internal_ok = 1;
        s.stable = slot;
        memcpy(s.stable_id, id, 32);
        break;
    }
    if (!internal_ok) return -1;
    journal_t empty = {.state = s};
    return append_record(io, &empty, 1U);
}

int b1_ota_boot(const ota_io_t *io, const b1_ota_internal_t *in)
{
    b1_ota_state_t s;
    journal_t journal;
    unsigned copy;
    int rc = journal_read(io, &journal, &copy);
    if (rc) return rc == -2 ? recover_factory(io, in) : -1;
    s = journal.state;
    if (!journal.magic) {
        /* 两份日志均空但已有包头：可能曾独立擦除日志，跳转前验证内部仍是出厂版。 */
        for (unsigned slot = 0; slot < 2U; ++slot) {
            uint8_t marker[4];
            if (io->read(base(slot), marker, sizeof(marker))) return -1;
            if (!memcmp(marker, "B1UP", sizeof(marker))) {
                if (!header_ok(in->factory_header) || inspect_image(io, in->read, 0U, in->factory_header, B1_OTA_NONE))
                    return recover_factory(io, in);
                break;
            }
        }
    }
    if (s.phase == B1_OTA_PENDING) {
        if (s.stable == B1_OTA_NONE && seed_factory(io, in, &s)) {
            /* 首版的回退副本尚未建立，内部 App 尚未修改。 */
            if (!header_ok(in->factory_header) || inspect_image(io, in->read, 0U, in->factory_header, B1_OTA_NONE))
                return -1;
            s.phase = B1_OTA_ROLLED_BACK;
            s.stable = B1_OTA_NONE;
            memset(s.stable_id, 0, 32);
            return record(io, &s);
        }
        uint8_t h[128], id[32];
        if (verify(io, s.stable, h)) return -1;
        b1_ota_id(h, id);
        if (memcmp(id, s.stable_id, 32)) return -1;
        if (install(io, in, s.candidate, s.candidate_id)) {
            s.phase = B1_OTA_RESTORING;
            if (record(io, &s)) return -1;
        } else {
            s.phase = B1_OTA_TRIAL;
        }
    }
    if (s.phase == B1_OTA_TRIAL) {
        if (s.trials < TRIAL_LIMIT) {
            ++s.trials;
            return record(io, &s) ? -1 : 1;
        }
        s.phase = B1_OTA_RESTORING;
        if (record(io, &s)) return -1;
    }
    if (s.phase == B1_OTA_RESTORING) {
        if (install(io, in, s.stable, s.stable_id)) return -1;
        s.phase = B1_OTA_ROLLED_BACK;
        return record(io, &s);
    }
    return 0;
}
