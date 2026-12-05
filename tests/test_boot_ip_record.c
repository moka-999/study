/* 实际 C 记录层回归：模拟 W25 擦后写入，逐字节截断更新；不访问设备。 */
#include "flash_layout.h"
#include "boot_fru.h"
#include "board_storage_config.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t sectors[4][FLASH_LAYOUT_SECTOR_SIZE];
static uint32_t writes, cut_after = UINT32_MAX;
static int fail_read_slot = -1;
static uint32_t total_record_length;
static uint32_t base_address = FLASH_LAYOUT_VOLTAGE_CAL_SLOT_A;
static int damage_after_write;

static int mock_read(flash_if_t *flash, uint32_t address, uint8_t *data, uint32_t length)
{
    (void)flash;
    assert(address >= base_address);
    unsigned slot = (address - base_address) / FLASH_LAYOUT_SECTOR_SIZE;
    unsigned offset = address % FLASH_LAYOUT_SECTOR_SIZE;
    assert(slot < 4U && length <= FLASH_LAYOUT_SECTOR_SIZE - offset);
    if ((int)slot == fail_read_slot) return IF_ERR;
    memcpy(data, sectors[slot] + offset, length);
    return IF_OK;
}

static int mock_write(flash_if_t *flash, uint32_t address, const uint8_t *data, uint32_t length)
{
    (void)flash;
    assert(address == FLASH_LAYOUT_FRU_SLOT_A || address == FLASH_LAYOUT_FRU_SLOT_B ||
           address == FLASH_LAYOUT_BOOT_IP_SLOT_A || address == FLASH_LAYOUT_BOOT_IP_SLOT_B ||
           address == FLASH_LAYOUT_VOLTAGE_CAL_SLOT_A || address == FLASH_LAYOUT_VOLTAGE_CAL_SLOT_B);
    assert(length <= 256U);
    uint8_t *sector = sectors[(address - base_address) / FLASH_LAYOUT_SECTOR_SIZE];
    memset(sector, 0xFF, FLASH_LAYOUT_SECTOR_SIZE);
    memcpy(sector, data, length < cut_after ? length : cut_after);
    if (damage_after_write) sector[length - 1U] ^= 1U;
    total_record_length = length;
    ++writes;
    return cut_after < length ? IF_ERR : IF_OK;
}

/* 直接构造已发布的 v1 字节布局，避免测试随生产结构体偏移一起变化。 */
static void put_legacy_fru(unsigned length, const uint8_t mac[6])
{
    memset(sectors, 0xff, sizeof(sectors));
    uint8_t *payload = sectors[0] + sizeof(flash_record_header_t);
    memset(payload, 0, length);
    payload[0] = 1;
    payload[2] = (uint8_t)length;
    memcpy(payload + 4, "custom product", sizeof("custom product"));
    unsigned serial = length == 160 ? 36 : 68;
    memcpy(payload + serial, "legacy serial", sizeof("legacy serial"));
    memcpy(payload + serial + 64, mac, 6);
    if (length == 192) payload[serial + 70] = 1; /* B1 mac_valid */
    flash_record_header_t header = {
        .magic = FLASH_RECORD_MAGIC,
        .format_version = FLASH_RECORD_FORMAT_VERSION,
        .record_type = FLASH_RECORD_TYPE_FRU,
        .generation = 41,
        .payload_length = length,
        .payload_crc32 = flash_crc32(payload, length),
    };
    memset(header.reserved, 0xff, sizeof(header.reserved));
    header.header_crc32 = flash_crc32((const uint8_t *)&header, offsetof(flash_record_header_t, header_crc32));
    memcpy(sectors[0], &header, sizeof(header));
}

static void test_boot_fru(flash_if_t *flash)
{
    const uint8_t mac[6] = {2, 1, 2, 3, 4, 5};
    fru_info_t out;
    base_address = FLASH_LAYOUT_FRU_SLOT_A;
    fail_read_slot = -1;
    memset(sectors, 0xff, sizeof(sectors));
    assert(boot_fru_prepare(flash, mac) == 0 && fru_info_load(flash, &out, NULL) == FLASH_STORE_OK);
    assert(strcmp(out.tester_name, TESTER_NAME) == 0 && memcmp(out.mac_address, mac, 6) == 0);
    unsigned before = writes;
    assert(boot_fru_prepare(flash, mac) == 0 && writes == before);
    for (unsigned length = 160; length <= 192; length += 32) {
        put_legacy_fru(length, mac);
        cut_after = sizeof(flash_record_header_t) + 1;
        assert(boot_fru_prepare(flash, NULL) != 0);
        assert(fru_info_load_legacy_v1(flash, &out, NULL) == FLASH_STORE_OK);
        cut_after = UINT32_MAX;
        assert(boot_fru_prepare(flash, NULL) == 0 && fru_info_load(flash, &out, NULL) == FLASH_STORE_OK);
        assert(out.schema_version == 2 && out.struct_size == 224);
        assert(strcmp(out.serial_number, "legacy serial") == 0 && memcmp(out.mac_address, mac, 6) == 0);
        assert(strcmp(out.product_name, "custom product") == 0 && strcmp(out.test_board, TESTER_BOARD_NAME) == 0);
    }
    flash_record_header_t header;
    memcpy(&header, sectors[0], sizeof(header));
    ++header.format_version;
    header.header_crc32 = flash_crc32((const uint8_t *)&header, offsetof(flash_record_header_t, header_crc32));
    memcpy(sectors[0], &header, sizeof(header));
    before = writes;
    assert(boot_fru_prepare(flash, mac) != 0 && writes == before);
    puts("PASS: real Boot FRU defaults, 160/192 migration, torn-write retry and future format");
}

int main(void)
{
    flash_if_t flash = {.read = mock_read, .write = mock_write};
    const uint8_t first[] = {192, 168, 1, 218}, second[] = {10, 3, 2, 119};
    uint8_t readback[4] = {1, 2, 3, 4};
    memset(sectors, 0xFF, sizeof(sectors));
    assert(boot_ip_record_load(&flash, readback) == FLASH_STORE_ERR_NOT_FOUND && readback[0] == 1);
    assert(boot_ip_record_save(&flash, (uint8_t[]){224,1,1,1}) == FLASH_STORE_ERR_PARAM);
    assert(boot_ip_record_save(&flash, (uint8_t[]){192,168,1,0}) == FLASH_STORE_ERR_PARAM);
    assert(boot_ip_record_save(&flash, first) == FLASH_STORE_OK && writes == 1U);
    assert(boot_ip_record_save(&flash, first) == FLASH_STORE_OK && writes == 1U);
    for (cut_after = 0U; cut_after < total_record_length; ++cut_after) {
        assert(boot_ip_record_save(&flash, second) == FLASH_STORE_ERR_IO);
        assert(boot_ip_record_load(&flash, readback) == FLASH_STORE_OK);
        assert(memcmp(readback, first, sizeof(readback)) == 0);
    }
    cut_after = UINT32_MAX;
    damage_after_write = 1;
    assert(boot_ip_record_save(&flash, second) == FLASH_STORE_ERR_VERIFY);
    damage_after_write = 0;
    assert(boot_ip_record_save(&flash, second) == FLASH_STORE_OK);
    assert(boot_ip_record_load(&flash, readback) == FLASH_STORE_OK);
    assert(memcmp(readback, second, sizeof(readback)) == 0);
    fail_read_slot = 3;
    unsigned before = writes;
    assert(boot_ip_record_save(&flash, first) == FLASH_STORE_ERR_IO && writes == before);
    fail_read_slot = -1;
    /* 模拟新固件留下 CRC 正确、当前固件不认识的记录，降级后不能覆盖。 */
    flash_record_header_t future;
    memcpy(&future, sectors[3], sizeof(future));
    ++future.format_version;
    future.header_crc32 = flash_crc32((uint8_t *)&future, offsetof(flash_record_header_t, header_crc32));
    memcpy(sectors[3], &future, sizeof(future));
    assert(boot_ip_record_save(&flash, first) == FLASH_STORE_ERR_UNSUPPORTED && writes == before);
    puts("PASS: boot IP A/B storage, every torn write, CRC, readback, I/O, duplicate and future format");

    /* 从空记录和原固件的六字节 v1 载荷起步，覆盖迁移断电及部分已确认轨。 */
    uint8_t valid = 99U;
    uint16_t gains[VOLTAGE_CAL_RAILS] = {99U};
    const uint16_t partial[] = {10000U, 10100U, 10000U};
    const uint16_t learned[] = {9874U, 10100U, 9985U};
    uint32_t ip_crc = flash_crc32(sectors[3], FLASH_LAYOUT_SECTOR_SIZE);
    assert(voltage_cal_record_load(&flash, &valid, gains) == FLASH_STORE_ERR_NOT_FOUND);
    assert(valid == 99U && gains[0] == 99U);
    assert(voltage_cal_record_save(&flash, 8U, partial) == FLASH_STORE_ERR_PARAM);
    assert(voltage_cal_record_save(&flash, 1U, partial) == FLASH_STORE_ERR_PARAM);
    assert(voltage_cal_record_save(&flash, 7U, (uint16_t[]){9699U, 10000U, 10000U}) == FLASH_STORE_ERR_PARAM);
    assert(voltage_cal_record_save(&flash, 7U, (uint16_t[]){10000U, 10000U, 10301U}) == FLASH_STORE_ERR_PARAM);
    const uint8_t old_payload[] = {1U, 0U, 6U, 0U, 3U, 2U};
    flash_record_header_t old;
    memset(&old, 0xFF, sizeof(old));
    old.magic = FLASH_RECORD_MAGIC;
    old.format_version = FLASH_RECORD_FORMAT_VERSION;
    old.record_type = FLASH_RECORD_TYPE_VOLTAGE_CAL;
    old.generation = 42U;
    old.payload_length = sizeof(old_payload);
    old.payload_crc32 = flash_crc32(old_payload, sizeof(old_payload));
    old.header_crc32 = flash_crc32((uint8_t *)&old, offsetof(flash_record_header_t, header_crc32));
    memcpy(sectors[0], &old, sizeof(old));
    memcpy(sectors[0] + sizeof(old), old_payload, sizeof(old_payload));
    assert(voltage_cal_record_load(&flash, &valid, gains) == FLASH_STORE_OK && valid == 3U);
    assert(memcmp(gains, partial, sizeof(gains)) == 0);
    before = writes;
    assert(voltage_cal_record_save(&flash, 3U, partial) == FLASH_STORE_OK && writes == before);
    for (cut_after = 0U; cut_after < sizeof(old) + 12U; ++cut_after) {
        assert(voltage_cal_record_save(&flash, 7U, learned) == FLASH_STORE_ERR_IO);
        assert(voltage_cal_record_load(&flash, &valid, gains) == FLASH_STORE_OK && valid == 3U);
        assert(memcmp(gains, partial, sizeof(gains)) == 0);
    }
    cut_after = UINT32_MAX;
    damage_after_write = 1;
    assert(voltage_cal_record_save(&flash, 7U, learned) == FLASH_STORE_ERR_VERIFY);
    damage_after_write = 0;
    assert(voltage_cal_record_save(&flash, 7U, learned) == FLASH_STORE_OK);
    assert(voltage_cal_record_load(&flash, &valid, gains) == FLASH_STORE_OK && valid == 7U);
    assert(memcmp(gains, learned, sizeof(gains)) == 0);
    before = writes;
    assert(voltage_cal_record_save(&flash, 7U, learned) == FLASH_STORE_OK && writes == before);
    fail_read_slot = 1;
    assert(voltage_cal_record_save(&flash, 3U, partial) == FLASH_STORE_ERR_IO && writes == before);
    fail_read_slot = -1;
    /* 最新记录 CRC 正确但系数为零，应按代次回退到 v1 两路结果。 */
    uint8_t *payload = sectors[1] + sizeof(future);
    memcpy(&future, sectors[1], sizeof(future));
    assert(future.generation == 43U);
    payload[6] = payload[7] = 0U;
    future.payload_crc32 = flash_crc32(payload, future.payload_length);
    future.header_crc32 = flash_crc32((uint8_t *)&future, offsetof(flash_record_header_t, header_crc32));
    memcpy(sectors[1], &future, sizeof(future));
    assert(voltage_cal_record_load(&flash, &valid, gains) == FLASH_STORE_OK && valid == 3U);
    assert(memcmp(gains, partial, sizeof(gains)) == 0);
    /* v3 有效 CRC 即按未知格式保留，两边都不再擦写。 */
    payload[0] = 3U;
    future.payload_crc32 = flash_crc32(payload, future.payload_length);
    future.header_crc32 = flash_crc32((uint8_t *)&future, offsetof(flash_record_header_t, header_crc32));
    memcpy(sectors[1], &future, sizeof(future));
    assert(voltage_cal_record_save(&flash, 3U, partial) == FLASH_STORE_ERR_UNSUPPORTED && writes == before);
    assert(ip_crc == flash_crc32(sectors[3], FLASH_LAYOUT_SECTOR_SIZE));
    puts("PASS: W25 voltage calibration v1/v2, per-rail gains, all torn writes and future records");
    test_boot_fru(&flash);
    return 0;
}
