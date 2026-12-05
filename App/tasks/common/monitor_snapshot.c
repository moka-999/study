#include "monitor_snapshot.h"

#define MONITOR_SAMPLE_STALE_MS 1000U

/* 0602仍使用单一sampleAgeMs，取两组有效测量中较老的采集起点，避免假刷新。 */
void monitor_snapshot_publish_time(monitor_snapshot_t *snapshot, uint32_t voltage_ms, uint32_t current_ms,
                                   uint32_t now_ms)
{
    uint32_t age_ms = 0U;
    const uint8_t groups[] = {MEMORY_MONITOR_VALID_VOLTAGE, MEMORY_MONITOR_VALID_IDD};
    const uint32_t times[] = {voltage_ms, current_ms};
    for (unsigned i = 0U; i < 2U; ++i) {
        if ((snapshot->memory.valid_mask & groups[i]) == 0U) continue;
        uint32_t group_age_ms = (uint32_t)(now_ms - times[i]);
        if (group_age_ms > MONITOR_SAMPLE_STALE_MS) {
            snapshot->memory.valid_mask &= (uint8_t)~groups[i];
        } else if (group_age_ms > age_ms) {
            age_ms = group_age_ms;
        }
    }
    snapshot->timestamp_ms = now_ms - age_ms;
}

void monitor_snapshot_validate_read(monitor_snapshot_t *snapshot, uint32_t now_ms, pwr_ctrl_state_t current_power)
{
    if (current_power != PWR_CTRL_STATE_ON || now_ms - snapshot->timestamp_ms > MONITOR_SAMPLE_STALE_MS)
        snapshot->memory.valid_mask = 0U;
}
