#ifndef MONITOR_SNAPSHOT_H
#define MONITOR_SNAPSHOT_H

#include "memory_sample.h"
#include "pwr_ctrl_state.h"

typedef struct {
    uint32_t timestamp_ms; /* 当前有效电压/电流中较老的采集起点，HAL毫秒时基。 */
    pwr_ctrl_state_t power_state;
    memory_monitor_sample_t memory;
    int32_t raw_voltage_mv[MEMORY_MONITOR_RAIL_COUNT]; /* 最近一次有效 AD 扫描，单位 mV。 */
    uint8_t cal_valid_mask; /* 位 0..2 分别表示 VDD1、VDD2、VDDQ 的系数已经验证。 */
    uint16_t cal_gain[MEMORY_MONITOR_RAIL_COUNT];  /* 实际应用的增益，10000 表示 1.0000。 */
    uint8_t cal_reason[MEMORY_MONITOR_RAIL_COUNT]; /* 每轨学习状态或最近一次未通过的原因。 */
    uint8_t cal_saved_mask;                        /* 已从 W25 读出或已写回验证的轨。 */
    int cal_storage_status;                        /* 最近一次 W25 操作返回的 FLASH_STORE 状态。 */
} monitor_snapshot_t;

/* At publication expire ADC and PAC separately and select the oldest remaining start.
 * On retrieval an expired publication or loss of power invalidates the complete snapshot. */
void monitor_snapshot_publish_time(monitor_snapshot_t *snapshot, uint32_t voltage_ms, uint32_t current_ms,
                                   uint32_t now_ms);
void monitor_snapshot_validate_read(monitor_snapshot_t *snapshot, uint32_t now_ms, pwr_ctrl_state_t current_power);

#endif
