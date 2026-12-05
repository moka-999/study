#ifndef MEMORY_SAMPLE_H
#define MEMORY_SAMPLE_H

#include "pac1934_measurement.h"

#define MEMORY_MONITOR_RAIL_COUNT 3U
#define MEMORY_MONITOR_VALID_VOLTAGE (1U << 0)
#define MEMORY_MONITOR_VALID_IDD (1U << 1)
#define MEMORY_MONITOR_VALID_TPS_STATUS (1U << 2)
#define MEMORY_MONITOR_VALID_ALL                                                                                       \
    (MEMORY_MONITOR_VALID_VOLTAGE | MEMORY_MONITOR_VALID_IDD | MEMORY_MONITOR_VALID_TPS_STATUS)

typedef struct {
    uint8_t valid_mask;                            /* 某器件失败时，仍保留其他有效数据。 */
    int32_t voltage_mv[MEMORY_MONITOR_RAIL_COUNT]; /* 驱动读出 AD 原值，监测任务应用逐轨补偿后发布，单位 mV。 */
    pac1934_measurement_t idd[MEMORY_MONITOR_RAIL_COUNT];
    uint8_t tps_status[MEMORY_MONITOR_RAIL_COUNT];
} memory_monitor_sample_t;

#endif
