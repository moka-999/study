/*
 * ============================================================================
 * W25Q256 版本信息 / FRU 双副本记录实现
 * ============================================================================
 */
#include "flash_layout.h"

#include <stddef.h>
#include <string.h>

#ifndef FIRMWARE_VERSION_MAJOR
#define FIRMWARE_VERSION_MAJOR 0
#endif
#ifndef FIRMWARE_VERSION_MINOR
#define FIRMWARE_VERSION_MINOR 1
#endif
#ifndef FIRMWARE_VERSION_PATCH
#define FIRMWARE_VERSION_PATCH 0
#endif
#ifndef FIRMWARE_BUILD_TIME_UTC
#define FIRMWARE_BUILD_TIME_UTC "unknown"
#endif
#ifndef FIRMWARE_BUILD_ID
#define FIRMWARE_BUILD_ID "unknown"
#endif
#ifndef FIRMWARE_TARGET
#define FIRMWARE_TARGET "b1-h743"
#endif
/*
 * 当前运行镜像的编译期身份。独立段由链接脚本 KEEP，即使 PC 查询命令尚未
 * 接入，也能在ELF中定位。长度和CRC保留为0；本结构不会自动写入W25。
 */
static const firmware_version_info_t s_current_firmware_version
    __attribute__((section(".firmware_version"), used)) = {
    .schema_version = FIRMWARE_VERSION_SCHEMA_VERSION,
    .struct_size    = sizeof(firmware_version_info_t),
    .version_major  = FIRMWARE_VERSION_MAJOR,
    .version_minor  = FIRMWARE_VERSION_MINOR,
    .version_patch  = FIRMWARE_VERSION_PATCH,
    .image_length   = 0U,
    .image_crc32    = 0U,
    .build_time_utc = FIRMWARE_BUILD_TIME_UTC,
    .build_id       = FIRMWARE_BUILD_ID,
    .target         = FIRMWARE_TARGET,
};

typedef enum {
    SLOT_EMPTY,
    SLOT_VALID,
    SLOT_INVALID,
    SLOT_IO_ERROR,
    SLOT_UNSUPPORTED,
} slot_state_t;

typedef struct {
    uint32_t slot_a;
    uint32_t slot_b;
    uint16_t record_type;
    uint32_t payload_size;
} record_area_t;

typedef struct {
    uint16_t schema_version;
    uint16_t struct_size;
    uint8_t octets[4]; /* IPv4 的四段按书写顺序保存。 */
} boot_ip_info_t;

_Static_assert(sizeof(boot_ip_info_t) == 8U, "启动地址记录固定为8字节");
static const record_area_t s_boot_ip_area = {
    FLASH_LAYOUT_BOOT_IP_SLOT_A, FLASH_LAYOUT_BOOT_IP_SLOT_B,
    FLASH_RECORD_TYPE_BOOT_IP, sizeof(boot_ip_info_t),
};

typedef struct {
    uint16_t schema_version;
    uint16_t struct_size;
    uint8_t valid_mask;
    uint8_t gain_mask;
} voltage_cal_v1_t;

typedef struct {
    uint16_t schema_version;
    uint16_t struct_size;
    uint8_t valid_mask;
    uint8_t reserved;
    uint16_t gains[VOLTAGE_CAL_RAILS];
} voltage_cal_info_t;

_Static_assert(sizeof(voltage_cal_v1_t) == 6U, "旧版电压档位记录固定为6字节");
_Static_assert(sizeof(voltage_cal_info_t) == 12U, "三轨万分比校准记录固定为12字节");
static const record_area_t s_voltage_cal_area = {
    FLASH_LAYOUT_VOLTAGE_CAL_SLOT_A, FLASH_LAYOUT_VOLTAGE_CAL_SLOT_B,
    FLASH_RECORD_TYPE_VOLTAGE_CAL, sizeof(voltage_cal_info_t),
};

static int voltage_cal_valid(const voltage_cal_info_t *value)
{
    if (value->valid_mask > 7U || value->reserved != 0U) return 0;
    for (unsigned i = 0; i < VOLTAGE_CAL_RAILS; ++i) {
        uint16_t gain = value->gains[i];
        if (gain < VOLTAGE_CAL_GAIN_MIN || gain > VOLTAGE_CAL_GAIN_MAX ||
            (!(value->valid_mask & (1U << i)) && gain != VOLTAGE_CAL_GAIN_ONE)) return 0;
    }
    return 1;
}

/*
 * FRU v1只用于从已量产/已调试的Flash平滑迁移。它与当前v2的
 * 前138字节字段顺序相同，但在site_label后直接进入22字节保留区。
 */
typedef struct {
    uint16_t schema_version;
    uint16_t struct_size;
    char     product_name[32];
    char     serial_number[32];
    char     hardware_revision[16];
    char     manufacturing_date[16];
    uint8_t  mac_address[6];
    uint8_t  network_mode;
    uint8_t  configured_ipv4[4];
    uint8_t  configured_netmask[4];
    uint8_t  configured_gateway[4];
    uint16_t service_port;
    char     site_label[16];
    uint8_t  reserved[22];
} fru_info_v1_t;

_Static_assert(sizeof(fru_info_v1_t) == 160U, "legacy FRU v1 layout changed");
_Static_assert(offsetof(fru_info_v1_t, site_label) == 122U,
               "legacy FRU v1 field offset changed");

/* B1早期布局含料号和MAC有效位，不能按V2的160字节v1解释。 */
typedef struct {
    uint16_t schema_version;
    uint16_t struct_size;
    char product_name[32];
    char part_number[32];
    char serial_number[32];
    char hardware_revision[16];
    char manufacturing_date[16];
    uint8_t mac_address[6];
    uint8_t mac_valid;
    uint8_t network_mode;
    uint8_t configured_ipv4[4];
    uint8_t configured_netmask[4];
    uint8_t configured_gateway[4];
    uint16_t service_port;
    char site_label[16];
    uint8_t reserved[22];
} fru_info_b1_v1_t;

/* 旧版本信息只读兼容；flags/build_number/git_commit不进入精简后的输出。 */
typedef struct {
    uint16_t schema_version;
    uint16_t struct_size;
    uint16_t version_major;
    uint16_t version_minor;
    uint16_t version_patch;
    uint16_t flags;
    uint32_t build_number;
    uint32_t image_length;
    uint32_t image_crc32;
    char build_time_utc[24];
    char git_commit[16];
    char build_id[16];
    char target[16];
} firmware_version_legacy_t;

_Static_assert(sizeof(fru_info_b1_v1_t) == 192U, "B1 legacy FRU size changed");
_Static_assert(offsetof(fru_info_b1_v1_t, serial_number) == 68U,
               "B1 legacy serial number offset changed");
_Static_assert(sizeof(firmware_version_legacy_t) == 96U,
               "legacy firmware version size changed");

static const record_area_t s_version_area = {
    FLASH_LAYOUT_VERSION_SLOT_A,
    FLASH_LAYOUT_VERSION_SLOT_B,
    FLASH_RECORD_TYPE_FIRMWARE_VERSION,
    sizeof(firmware_version_info_t),
};

static const record_area_t s_fru_area = {
    FLASH_LAYOUT_FRU_SLOT_A,
    FLASH_LAYOUT_FRU_SLOT_B,
    FLASH_RECORD_TYPE_FRU,
    sizeof(fru_info_t),
};

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, uint32_t length)
{
    while (length-- != 0U) {
        crc ^= *data++;
        for (uint32_t bit = 0U; bit < 8U; ++bit) {
            crc = (crc >> 1U) ^ (0xEDB88320UL & (0UL - (crc & 1UL)));
        }
    }
    return crc;
}

uint32_t flash_crc32(const uint8_t *data, uint32_t length)
{
    if (data == NULL && length != 0U) return 0U;
    return crc32_update(0xFFFFFFFFUL, data, length) ^ 0xFFFFFFFFUL;
}

const firmware_version_info_t *firmware_version_current(void)
{
    return &s_current_firmware_version;
}

void fru_info_init(fru_info_t *fru)
{
    if (fru == NULL) {
        return;
    }

    memset(fru, 0, sizeof(*fru));
    fru->schema_version = FRU_INFO_SCHEMA_VERSION;
    fru->struct_size = sizeof(*fru);
    memset(fru->reserved, 0xFF, sizeof(fru->reserved));
}

static int flash_interface_is_valid(const flash_if_t *flash)
{
    return flash != NULL && flash->read != NULL;
}

static int fixed_string_is_terminated(const char *text, uint32_t capacity)
{
    return text != NULL && memchr(text, '\0', capacity) != NULL;
}

static int ipv4_is_zero(const uint8_t address[4])
{
    return address[0] == 0U && address[1] == 0U &&
           address[2] == 0U && address[3] == 0U;
}

static int boot_ip_is_valid(const uint8_t octets[4])
{
    return octets && octets[0] > 0U && octets[0] < 224U && octets[0] != 127U &&
           octets[3] > 0U && octets[3] < 255U;
}

static int firmware_info_is_valid(const firmware_version_info_t *info)
{
    return info != NULL &&
           info->schema_version == FIRMWARE_VERSION_SCHEMA_VERSION &&
           info->struct_size == sizeof(*info) &&
           fixed_string_is_terminated(info->build_time_utc,
                                      sizeof(info->build_time_utc)) &&
           fixed_string_is_terminated(info->build_id, sizeof(info->build_id)) &&
           fixed_string_is_terminated(info->target, sizeof(info->target));
}

static int fru_is_valid(const fru_info_t *fru)
{
    return fru != NULL &&
           fru->schema_version == FRU_INFO_SCHEMA_VERSION &&
           fru->struct_size == sizeof(*fru) &&
           fru->network_mode <= FRU_NETWORK_MODE_DHCP &&
           fixed_string_is_terminated(fru->product_name,
                                      sizeof(fru->product_name)) &&
           fixed_string_is_terminated(fru->serial_number,
                                      sizeof(fru->serial_number)) &&
           fixed_string_is_terminated(fru->hardware_revision,
                                      sizeof(fru->hardware_revision)) &&
           fixed_string_is_terminated(fru->manufacturing_date,
                                      sizeof(fru->manufacturing_date)) &&
           fixed_string_is_terminated(fru->site_label,
                                      sizeof(fru->site_label)) &&
           fixed_string_is_terminated(fru->tester_name,
                                      sizeof(fru->tester_name)) &&
           fixed_string_is_terminated(fru->test_board,
                                      sizeof(fru->test_board)) &&
           (fru->network_mode == FRU_NETWORK_MODE_UNSET ||
            fru->service_port != 0U) &&
           (fru->network_mode != FRU_NETWORK_MODE_STATIC ||
            (!ipv4_is_zero(fru->configured_ipv4) &&
             !ipv4_is_zero(fru->configured_netmask)));
}

static int generation_is_newer(uint32_t left, uint32_t right)
{
    /* 有符号差值使 0xFFFFFFFF -> 0 的自然回绕仍能判定为“更新”。 */
    return (int32_t)(left - right) > 0;
}

static int legacy_version_is_valid(const firmware_version_legacy_t *info)
{
    return info->schema_version == 1U && info->struct_size == sizeof(*info) &&
           fixed_string_is_terminated(info->build_time_utc, sizeof(info->build_time_utc)) &&
           fixed_string_is_terminated(info->git_commit, sizeof(info->git_commit)) &&
           fixed_string_is_terminated(info->build_id, sizeof(info->build_id)) &&
           fixed_string_is_terminated(info->target, sizeof(info->target));
}

/* CRC 后按盘上长度解释字节，通过 union 保证各字段自然对齐。 */
typedef union {
    fru_info_t fru;
    fru_info_v1_t fru160;
    fru_info_b1_v1_t fru192;
    firmware_version_info_t version;
    firmware_version_legacy_t version96;
    boot_ip_info_t boot_ip;
    voltage_cal_info_t cal;
    voltage_cal_v1_t cal_v1;
} record_payload_t;

typedef struct {
    record_payload_t value;
    uint32_t generation;
    int legacy;
} record_slot_t;

static void convert_fru_v1(const fru_info_v1_t *old, fru_info_t *fru)
{
    fru_info_init(fru);
    /* 160 字节版与 v2 共享字段前缀，保留 v2 的 schema 和 struct_size。 */
    memcpy((uint8_t *)fru + 4U, (const uint8_t *)old + 4U, offsetof(fru_info_t, tester_name) - 4U);
    memcpy(fru->reserved, old->reserved, sizeof(fru->reserved));
}

static void convert_b1_fru_v1(const fru_info_b1_v1_t *old, fru_info_t *fru)
{
    fru_info_init(fru);
    memcpy(fru->product_name, old->product_name, sizeof(fru->product_name));
    memcpy(fru->serial_number, old->serial_number, sizeof(fru->serial_number));
    memcpy(fru->hardware_revision, old->hardware_revision, sizeof(fru->hardware_revision));
    memcpy(fru->manufacturing_date, old->manufacturing_date, sizeof(fru->manufacturing_date));
    if (old->mac_valid) memcpy(fru->mac_address, old->mac_address, sizeof(fru->mac_address));
    fru->network_mode = old->network_mode;
    memcpy(fru->configured_ipv4, old->configured_ipv4, sizeof(fru->configured_ipv4));
    memcpy(fru->configured_netmask, old->configured_netmask, sizeof(fru->configured_netmask));
    memcpy(fru->configured_gateway, old->configured_gateway, sizeof(fru->configured_gateway));
    fru->service_port = old->service_port;
    memcpy(fru->site_label, old->site_label, sizeof(fru->site_label));
    memcpy(fru->reserved, old->reserved, sizeof(fru->reserved));
}

static void convert_version(const firmware_version_legacy_t *old, firmware_version_info_t *value)
{
    memset(value, 0, sizeof(*value));
    value->schema_version = FIRMWARE_VERSION_SCHEMA_VERSION;
    value->struct_size = sizeof(*value);
    value->version_major = old->version_major;
    value->version_minor = old->version_minor;
    value->version_patch = old->version_patch;
    value->image_length = old->image_length;
    value->image_crc32 = old->image_crc32;
    memcpy(value->build_time_utc, old->build_time_utc, sizeof(value->build_time_utc));
    memcpy(value->build_id, old->build_id, sizeof(value->build_id));
    memcpy(value->target, old->target, sizeof(value->target));
}

static int decode_record(const record_area_t *area, uint32_t length, const record_payload_t *raw, record_slot_t *slot)
{
    record_payload_t *value = &slot->value;
    slot->legacy = length != area->payload_size;
    if (!slot->legacy) memcpy(value, raw, length);
    switch (area->record_type) {
    case FLASH_RECORD_TYPE_BOOT_IP:
        return boot_ip_is_valid(value->boot_ip.octets);
    case FLASH_RECORD_TYPE_VOLTAGE_CAL:
        if (slot->legacy) {
            const voltage_cal_v1_t *old = &raw->cal_v1;
            if ((old->gain_mask & old->valid_mask) != old->gain_mask) return 0;
            value->cal = (voltage_cal_info_t){
                .schema_version = 2U, .struct_size = sizeof(value->cal), .valid_mask = old->valid_mask};
            for (unsigned i = 0; i < VOLTAGE_CAL_RAILS; ++i)
                value->cal.gains[i] = old->gain_mask & (1U << i) ? 10100U : VOLTAGE_CAL_GAIN_ONE;
        }
        return voltage_cal_valid(&value->cal);
    case FLASH_RECORD_TYPE_FRU:
        if (length == sizeof(raw->fru160)) {
            convert_fru_v1(&raw->fru160, &value->fru);
        } else if (length == sizeof(raw->fru192)) {
            const fru_info_b1_v1_t *old = &raw->fru192;
            if (old->mac_valid > 1U || !fixed_string_is_terminated(old->part_number, sizeof(old->part_number)))
                return 0;
            convert_b1_fru_v1(old, &value->fru);
        }
        return fru_is_valid(&value->fru);
    case FLASH_RECORD_TYPE_FIRMWARE_VERSION:
        if (slot->legacy) {
            if (!legacy_version_is_valid(&raw->version96)) return 0;
            convert_version(&raw->version96, &value->version);
        }
        return firmware_info_is_valid(&value->version);
    default:
        return 0;
    }
}

/* 只识别已知持久化ABI；同为schema=1也必须同时核对struct_size。 */
static int record_layout_is_known(const flash_record_header_t *header,
                                  uint16_t expected_type, const uint16_t prefix[2])
{
    if (header->format_version != FLASH_RECORD_FORMAT_VERSION ||
        header->record_type != expected_type || prefix[1] != header->payload_length) {
        return 0;
    }
    if (expected_type == FLASH_RECORD_TYPE_BOOT_IP) {
        return prefix[0] == 1U && prefix[1] == sizeof(boot_ip_info_t);
    }
    if (expected_type == FLASH_RECORD_TYPE_VOLTAGE_CAL) {
        return (prefix[0] == 1U && prefix[1] == sizeof(voltage_cal_v1_t)) ||
               (prefix[0] == 2U && prefix[1] == sizeof(voltage_cal_info_t));
    }
    if (expected_type == FLASH_RECORD_TYPE_FRU) {
        return (prefix[0] == 2U && prefix[1] == sizeof(fru_info_t)) ||
               (prefix[0] == 1U && (prefix[1] == sizeof(fru_info_v1_t) ||
                                    prefix[1] == sizeof(fru_info_b1_v1_t)));
    }
    return prefix[0] == 1U && (prefix[1] == sizeof(firmware_version_info_t) ||
                              prefix[1] == sizeof(firmware_version_legacy_t));
}

/* 未知格式不能借用当前结构大小读取；分块验证CRC，最多读取本4KiB扇区。 */
static slot_state_t check_unknown_record(flash_if_t *flash, uint32_t address,
                                         const flash_record_header_t *header)
{
    uint8_t chunk[64];
    uint32_t crc = 0xFFFFFFFFUL;
    if (header->payload_length > FLASH_LAYOUT_SECTOR_SIZE - sizeof(*header)) {
        /* 头CRC有效却超出当前槽容量，保守拒绝覆盖，也不能越界探测。 */
        return SLOT_UNSUPPORTED;
    }
    for (uint32_t offset = 0U; offset < header->payload_length;) {
        uint32_t count = header->payload_length - offset;
        if (count > sizeof(chunk)) count = sizeof(chunk);
        if (flash->read(flash, address + sizeof(*header) + offset, chunk, count) != IF_OK) {
            return SLOT_IO_ERROR;
        }
        crc = crc32_update(crc, chunk, count);
        offset += count;
    }
    return (crc ^ 0xFFFFFFFFUL) == header->payload_crc32
               ? SLOT_UNSUPPORTED : SLOT_INVALID;
}

static slot_state_t read_slot(flash_if_t *flash, const record_area_t *area, uint32_t address, record_slot_t *slot)
{
    flash_record_header_t header;
    if (flash->read(flash, address, (uint8_t *)&header, sizeof(header)) != IF_OK) return SLOT_IO_ERROR;
    if (header.magic == 0xFFFFFFFFUL) return SLOT_EMPTY;
    if (header.magic != FLASH_RECORD_MAGIC ||
        header.header_crc32 != flash_crc32((const uint8_t *)&header, offsetof(flash_record_header_t, header_crc32)))
        return SLOT_INVALID;

    record_payload_t raw;
    uint16_t prefix[2];
    if (header.payload_length < sizeof(prefix) || header.payload_length > sizeof(raw))
        return check_unknown_record(flash, address, &header);
    if (flash->read(flash, address + sizeof(header), (uint8_t *)&raw, header.payload_length) != IF_OK)
        return SLOT_IO_ERROR;
    if (flash_crc32((const uint8_t *)&raw, header.payload_length) != header.payload_crc32) return SLOT_INVALID;
    memcpy(prefix, &raw, sizeof(prefix));
    if (!record_layout_is_known(&header, area->record_type, prefix)) return SLOT_UNSUPPORTED;
    slot->generation = header.generation;
    return decode_record(area, header.payload_length, &raw, slot) ? SLOT_VALID : SLOT_INVALID;
}

typedef enum { READ_LATEST, READ_LEGACY_FRU, SELECT_FOR_WRITE } selection_t;

static int is_app_config(const record_area_t *area)
{
    return area == &s_boot_ip_area || area == &s_voltage_cal_area;
}

/* 每份物理副本只读一次。保留两类配置的严格 I/O 语义，以及 FRU/版本的可用副本回退。 */
static int select_record(flash_if_t *flash, const record_area_t *area, selection_t mode, record_slot_t *latest,
                         uint32_t *next_address)
{
    record_slot_t other;
    slot_state_t a = read_slot(flash, area, area->slot_a, latest);
    slot_state_t b = read_slot(flash, area, area->slot_b, &other);
    int io_error = a == SLOT_IO_ERROR || b == SLOT_IO_ERROR;
    if (is_app_config(area) && io_error) return FLASH_STORE_ERR_IO;
    if (a == SLOT_UNSUPPORTED || b == SLOT_UNSUPPORTED) return FLASH_STORE_ERR_UNSUPPORTED;
    if (mode == SELECT_FOR_WRITE && io_error) return FLASH_STORE_ERR_IO;
    if (mode == READ_LEGACY_FRU) {
        if (a == SLOT_VALID && !latest->legacy) a = SLOT_INVALID;
        if (b == SLOT_VALID && !other.legacy) b = SLOT_INVALID;
    }

    if (next_address) *next_address = area->slot_a;
    if (a != SLOT_VALID && b != SLOT_VALID) {
        if (io_error) return FLASH_STORE_ERR_IO;
        return a == SLOT_INVALID || b == SLOT_INVALID ? FLASH_STORE_ERR_CORRUPT : FLASH_STORE_ERR_NOT_FOUND;
    }

    /* 通常选较新副本，同代选 A。版本/FRU 查询的旧格式必须严格比当前格式更新。 */
    if (b == SLOT_VALID && (a != SLOT_VALID || generation_is_newer(other.generation, latest->generation) ||
                            (mode == READ_LATEST && !is_app_config(area) && latest->legacy && !other.legacy &&
                             !generation_is_newer(latest->generation, other.generation)))) {
        *latest = other;
    } else if (next_address) {
        *next_address = area->slot_b;
    }
    return FLASH_STORE_OK;
}

static int load_record(flash_if_t *flash, const record_area_t *area, selection_t mode, void *payload,
                       uint32_t *generation)
{
    if (!flash_interface_is_valid(flash) || !payload) return FLASH_STORE_ERR_PARAM;
    record_slot_t latest;
    int rc = select_record(flash, area, mode, &latest, NULL);
    if (rc != FLASH_STORE_OK) return rc;
    if (generation) *generation = latest.generation;
    if (area == &s_fru_area && mode == READ_LATEST && latest.legacy) {
        memset(payload, 0, area->payload_size);
        return FLASH_STORE_ERR_LEGACY;
    }
    memcpy(payload, &latest.value, area->payload_size);
    return FLASH_STORE_OK;
}

static int save_record(flash_if_t *flash, const record_area_t *area,
                       const void *payload, uint32_t *generation)
{
    if (!flash_interface_is_valid(flash) || !flash->write || !payload) return FLASH_STORE_ERR_PARAM;
    record_slot_t latest;
    uint32_t target_address;
    uint32_t next_generation = 1U;
    int rc = select_record(flash, area, SELECT_FOR_WRITE, &latest, &target_address);
    if (rc == FLASH_STORE_OK) {
        if (is_app_config(area) && memcmp(&latest.value, payload, area->payload_size) == 0) return FLASH_STORE_OK;
        next_generation = latest.generation + 1U;
    } else if (rc != FLASH_STORE_ERR_NOT_FOUND && rc != FLASH_STORE_ERR_CORRUPT) {
        return rc;
    }

    uint8_t record[sizeof(flash_record_header_t) + sizeof(record_payload_t)];
    flash_record_header_t new_header;
    memset(&new_header, 0xFF, sizeof(new_header));
    new_header.magic = FLASH_RECORD_MAGIC;
    new_header.format_version = FLASH_RECORD_FORMAT_VERSION;
    new_header.record_type = area->record_type;
    new_header.generation = next_generation;
    new_header.payload_length = area->payload_size;
    new_header.payload_crc32 = flash_crc32(payload, area->payload_size);
    new_header.header_crc32 = flash_crc32((const uint8_t *)&new_header,
                                         offsetof(flash_record_header_t, header_crc32));

    memcpy(record, &new_header, sizeof(new_header));
    memcpy(record + sizeof(new_header), payload, area->payload_size);

    /*
     * flash_if.write 对目标扇区执行一次完整 RMW。这里只发起一次连续写，
     * 避免“先写头、再写载荷”造成同一扇区被擦写两次。
     */
    if (flash->write(flash, target_address, record,
                     sizeof(new_header) + area->payload_size) != IF_OK) {
        return FLASH_STORE_ERR_IO;
    }

    if (read_slot(flash, area, target_address, &latest) != SLOT_VALID || latest.legacy ||
        latest.generation != next_generation || memcmp(&latest.value, payload, area->payload_size) != 0) {
        return FLASH_STORE_ERR_VERIFY;
    }

    if (generation != NULL) {
        *generation = next_generation;
    }
    return FLASH_STORE_OK;
}

int boot_ip_record_load(flash_if_t *flash, uint8_t octets[4])
{
    if (!octets) return FLASH_STORE_ERR_PARAM;
    boot_ip_info_t current;
    int rc = load_record(flash, &s_boot_ip_area, READ_LATEST, &current, NULL);
    if (rc == FLASH_STORE_OK) memcpy(octets, current.octets, sizeof(current.octets));
    return rc;
}

int boot_ip_record_save(flash_if_t *flash, const uint8_t octets[4])
{
    if (!boot_ip_is_valid(octets)) return FLASH_STORE_ERR_PARAM;
    boot_ip_info_t value = {1U, sizeof(boot_ip_info_t), {0}};
    memcpy(value.octets, octets, sizeof(value.octets));
    return save_record(flash, &s_boot_ip_area, &value, NULL);
}

int voltage_cal_record_load(flash_if_t *flash, uint8_t *valid_mask, uint16_t gains[VOLTAGE_CAL_RAILS])
{
    if (!valid_mask || !gains) return FLASH_STORE_ERR_PARAM;
    voltage_cal_info_t value;
    int rc = load_record(flash, &s_voltage_cal_area, READ_LATEST, &value, NULL);
    if (rc == FLASH_STORE_OK) {
        *valid_mask = value.valid_mask;
        memcpy(gains, value.gains, sizeof(value.gains));
    }
    return rc;
}

int voltage_cal_record_save(flash_if_t *flash, uint8_t valid_mask, const uint16_t gains[VOLTAGE_CAL_RAILS])
{
    if (!gains) return FLASH_STORE_ERR_PARAM;
    voltage_cal_info_t value = {.schema_version = 2U, .struct_size = sizeof(value), .valid_mask = valid_mask};
    memcpy(value.gains, gains, sizeof(value.gains));
    if (!voltage_cal_valid(&value)) return FLASH_STORE_ERR_PARAM;
    return save_record(flash, &s_voltage_cal_area, &value, NULL);
}

int firmware_version_load(flash_if_t *flash, firmware_version_info_t *info,
                          uint32_t *generation)
{
    return load_record(flash, &s_version_area, READ_LATEST, info, generation);
}

int firmware_version_save(flash_if_t *flash, const firmware_version_info_t *info,
                          uint32_t *generation)
{
    if (!firmware_info_is_valid(info)) {
        return FLASH_STORE_ERR_PARAM;
    }
    return save_record(flash, &s_version_area, info, generation);
}

int fru_info_load(flash_if_t *flash, fru_info_t *fru, uint32_t *generation)
{
    return load_record(flash, &s_fru_area, READ_LATEST, fru, generation);
}

int fru_info_save(flash_if_t *flash, const fru_info_t *fru,
                  uint32_t *generation)
{
    if (!fru_is_valid(fru)) {
        return FLASH_STORE_ERR_PARAM;
    }
    return save_record(flash, &s_fru_area, fru, generation);
}

int fru_info_load_legacy_v1(flash_if_t *flash, fru_info_t *fru,
                            uint32_t *generation)
{
    return load_record(flash, &s_fru_area, READ_LEGACY_FRU, fru, generation);
}
