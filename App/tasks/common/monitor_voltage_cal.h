/* B1 监测任务内部入口：PAC 作为相对参考，只修正 AD 的上报电压。 */
#ifndef MONITOR_VOLTAGE_CAL_H
#define MONITOR_VOLTAGE_CAL_H
#include "monitor_task.h"

void monitor_cal_load(void);
void monitor_cal_reset_candidates(void);
void monitor_cal_observe_pac(const memory_monitor_sample_t *sample, uint32_t now_ms);
/* 当前扫描满足采样数量且仍需学习时，返回非零，允许调度一次 PAC 均值读取。 */
int monitor_cal_needs_pac_avg(void);
/* 每次完成三轨扫描后调用。非标称配置传 nominal_mv=NULL，未读到本次硬件均值传 pac_avg_mv=NULL。 */
void monitor_cal_apply_ad(monitor_snapshot_t *snapshot, uint32_t begin_ms, uint32_t end_ms,
                          const uint16_t nominal_mv[MEMORY_MONITOR_RAIL_COUNT],
                          const uint16_t pac_avg_mv[MEMORY_MONITOR_RAIL_COUNT]);
const char *monitor_cal_reason_name(uint8_t reason);
void monitor_cal_storage_poll(monitor_snapshot_t *snapshot, uint32_t now_ms);
#endif
