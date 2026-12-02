/* 实际 C 记录层回归：模拟 W25 擦后写入，逐字节截断更新；不访问设备。 */
#include "flash_layout.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t sectors[4][FLASH_LAYOUT_SECTOR_SIZE];
static uint32_t writes, cut_after = UINT32_MAX;
static int fail_read_slot = -1;
static uint32_t total_record_length;
static int damage_after_write;

static int mock_read(flash_if_t *flash, uint32_t address, uint8_t *data, uint32_t length)
{
    (void)flash;
    assert(address >= FLASH_LAYOUT_VOLTAGE_CAL_SLOT_A);
    unsigned slot = (address - FLASH_LAYOUT_VOLTAGE_CAL_SLOT_A) / FLASH_LAYOUT_SECTOR_SIZE;
    unsigned offset = address % FLASH_LAYOUT_SECTOR_SIZE;
    assert(slot < 4U && length <= FLASH_LAYOUT_SECTOR_SIZE - offset);
    if ((int)slot == fail_read_slot) return IF_ERR;
    memcpy(data, sectors[slot] + offset, length);
    return IF_OK;
}

static int mock_write(flash_if_t *flash, uint32_t address, const uint8_t *data, uint32_t length)
{
    (void)flash;
    assert(address == FLASH_LAYOUT_BOOT_IP_SLOT_A || address == FLASH_LAYOUT_BOOT_IP_SLOT_B ||
           address == FLASH_LAYOUT_VOLTAGE_CAL_SLOT_A || address == FLASH_LAYOUT_VOLTAGE_CAL_SLOT_B);
    assert(length <= 256U);
    uint8_t *sector = sectors[(address - FLASH_LAYOUT_VOLTAGE_CAL_SLOT_A) / FLASH_LAYOUT_SECTOR_SIZE];
    memset(sector, 0xFF, FLASH_LAYOUT_SECTOR_SIZE);
    memcpy(sector, data, length < cut_after ? length : cut_after);
    if (damage_after_write) sector[length - 1U] ^= 1U;
    total_record_length = length;
    ++writes;
    return cut_after < length ? IF_ERR : IF_OK;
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

    /* 先存已选两路，再补第三路；每个写入截断点均应恢复前一版系数。 */
    uint8_t valid = 99U, gain = 99U;
    uint32_t ip_crc = flash_crc32(sectors[3], FLASH_LAYOUT_SECTOR_SIZE);
    assert(voltage_cal_record_load(&flash, &valid, &gain) == FLASH_STORE_ERR_NOT_FOUND);
    assert(valid == 99U && gain == 99U);
    assert(voltage_cal_record_save(&flash, 8U, 0U) == FLASH_STORE_ERR_PARAM);
    assert(voltage_cal_record_save(&flash, 3U, 4U) == FLASH_STORE_ERR_PARAM);
    assert(voltage_cal_record_save(&flash, 3U, 2U) == FLASH_STORE_OK);
    before = writes;
    assert(voltage_cal_record_save(&flash, 3U, 2U) == FLASH_STORE_OK && writes == before);
    for (cut_after = 0U; cut_after < total_record_length; ++cut_after) {
        assert(voltage_cal_record_save(&flash, 7U, 6U) == FLASH_STORE_ERR_IO);
        assert(voltage_cal_record_load(&flash, &valid, &gain) == FLASH_STORE_OK && valid == 3U && gain == 2U);
    }
    cut_after = UINT32_MAX;
    damage_after_write = 1;
    assert(voltage_cal_record_save(&flash, 7U, 6U) == FLASH_STORE_ERR_VERIFY);
    damage_after_write = 0;
    assert(voltage_cal_record_save(&flash, 7U, 6U) == FLASH_STORE_OK);
    assert(voltage_cal_record_load(&flash, &valid, &gain) == FLASH_STORE_OK && valid == 7U && gain == 6U);
    before = writes;
    fail_read_slot = 1;
    assert(voltage_cal_record_save(&flash, 3U, 2U) == FLASH_STORE_ERR_IO && writes == before);
    fail_read_slot = -1;
    /* 模拟 CRC 正确但掩码语义错误的最新记录，回退到较早的两路结果。 */
    uint8_t *payload = sectors[1] + sizeof(future);
    memcpy(&future, sectors[1], sizeof(future));
    payload[5] = 8U;
    future.payload_crc32 = flash_crc32(payload, future.payload_length);
    future.header_crc32 = flash_crc32((uint8_t *)&future, offsetof(flash_record_header_t, header_crc32));
    memcpy(sectors[1], &future, sizeof(future));
    assert(voltage_cal_record_load(&flash, &valid, &gain) == FLASH_STORE_OK && valid == 3U && gain == 2U);
    ++future.format_version;
    future.header_crc32 = flash_crc32((uint8_t *)&future, offsetof(flash_record_header_t, header_crc32));
    memcpy(sectors[1], &future, sizeof(future));
    assert(voltage_cal_record_save(&flash, 3U, 2U) == FLASH_STORE_ERR_UNSUPPORTED && writes == before);
    assert(ip_crc == flash_crc32(sectors[3], FLASH_LAYOUT_SECTOR_SIZE));
    puts("PASS: separate W25 voltage calibration masks, all torn writes, invalid and future records");
    return 0;
}
