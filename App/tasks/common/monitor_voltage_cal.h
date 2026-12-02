/* B1 监测任务内部入口：PAC 作为相对参考，只修正 AD 的上报电压。 */
#ifndef MONITOR_VOLTAGE_CAL_H
#define MONITOR_VOLTAGE_CAL_H
#include "monitor_task.h"

void monitor_cal_load(void);
void monitor_cal_reset_candidates(void);
void monitor_cal_observe_pac(const memory_monitor_sample_t *sample, uint32_t now_ms);
/* 每次完成三轨扫描后调用。仅在三轨均配置为标称时传入标称 mV 数组，其余传 NULL。 */
void monitor_cal_apply_ad(monitor_snapshot_t *snapshot, uint32_t begin_ms, uint32_t end_ms,
                          const uint16_t nominal_mv[MEMORY_MONITOR_RAIL_COUNT]);
const char *monitor_cal_reason_name(uint8_t reason);
void monitor_cal_storage_poll(monitor_snapshot_t *snapshot, uint32_t now_ms);
#endif
