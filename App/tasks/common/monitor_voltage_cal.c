/* B1 三路 AD 分别比较原值和乘 1.01 的结果。PAC 只作稳态参考，不修正电源输出。 */
#include "monitor_voltage_cal.h"
#include "board_adc_config.h"
#include "board_storage_config.h"
#include "flash_bsp.h"
#include "flash_layout.h"
#include "FreeRTOS.h"
#include "task.h"
#include <string.h>

#define RAIL_MASK ((1U << MEMORY_MONITOR_RAIL_COUNT) - 1U)
#define PAC_MAX_GAP_MS 100U
#define AD_MAX_SCAN_MS 500U
#define STORAGE_RETRY_MS 30000U

typedef struct {
    uint32_t stable_since_ms;
    int32_t pac_min, pac_max, ad_min, ad_max;
    uint8_t pac_active, scans, gain;
} rail_candidate_t;

static rail_candidate_t s_rails[MEMORY_MONITOR_RAIL_COUNT];
static uint8_t s_valid, s_gain, s_saved, s_frozen, s_learn;
static enum { WRITE_IDLE, WRITE_BUSY, WRITE_BACKOFF } s_write_state;
static uint32_t s_last_pac_ms, s_last_attempt_ms;
static int s_storage = FLASH_STORE_ERR_NOT_FOUND;

void monitor_cal_reset_candidates(void)
{
    taskENTER_CRITICAL();
    memset(s_rails, 0, sizeof(s_rails));
    taskEXIT_CRITICAL();
}

void monitor_voltage_cal_freeze(int freeze)
{
    taskENTER_CRITICAL();
    if (s_frozen != (freeze != 0)) {
        s_frozen = freeze != 0;
        memset(s_rails, 0, sizeof(s_rails));
    }
    taskEXIT_CRITICAL();
}

void monitor_cal_load(void)
{
    uint8_t valid = 0U, gain = 0U;
    int rc = board_voltage_cal_load(&valid, &gain);
    taskENTER_CRITICAL();
    s_valid = s_saved = rc == FLASH_STORE_OK ? valid : 0U;
    s_gain = rc == FLASH_STORE_OK ? gain : 0U;
    s_storage = rc;
    s_learn = rc == FLASH_STORE_OK || rc == FLASH_STORE_ERR_NOT_FOUND || rc == FLASH_STORE_ERR_CORRUPT;
    taskEXIT_CRITICAL();
}

/* 保持整个稳态区间的极差；超过门限时由调用者从当前点重新建窗。 */
static int in_stable_span(int32_t value, int32_t *low, int32_t *high)
{
    if (value < *low) *low = value;
    if (value > *high) *high = value;
    return *high - *low <= BOARD_AD_CAL_STABLE_SPAN_MV;
}

void monitor_cal_observe_pac(const memory_monitor_sample_t *sample, uint32_t now_ms)
{
    taskENTER_CRITICAL();
    if (s_learn && !s_frozen && s_valid != RAIL_MASK) {
        for (unsigned i = 0; i < MEMORY_MONITOR_RAIL_COUNT; ++i) {
            rail_candidate_t *r = &s_rails[i];
            if (!(sample->valid_mask & MEMORY_MONITOR_VALID_IDD)) {
                r->pac_active = 0U;
                r->scans = 0U;
                continue;
            }
            int32_t mv = (int32_t)sample->idd[i].vbus_mv;
            if (!r->pac_active || now_ms - s_last_pac_ms > PAC_MAX_GAP_MS ||
                !in_stable_span(mv, &r->pac_min, &r->pac_max)) {
                r->stable_since_ms = now_ms;
                r->pac_min = r->pac_max = mv;
                r->pac_active = 1U;
                r->scans = 0U;
            }
        }
        s_last_pac_ms = now_ms;
    }
    taskEXIT_CRITICAL();
}

static int32_t difference(int32_t a, int32_t b) { return a > b ? a - b : b - a; }

/* 实测 AD 输入为 0..AVDD；用整数 mV 四舍五入，避免统计与快照分别补偿。 */
static int32_t gained(int32_t raw) { return raw + (raw + 50) / 100; }

static void consider_rail(unsigned i, int32_t raw, int32_t pac, uint32_t scan_ms, uint32_t now)
{
    rail_candidate_t *r = &s_rails[i];
    if (!r->pac_active || scan_ms > AD_MAX_SCAN_MS || now - s_last_pac_ms > PAC_MAX_GAP_MS ||
        now - r->stable_since_ms < scan_ms) {
        r->scans = 0U;
        return;
    }
    int32_t raw_error = difference(raw, pac);
    int32_t gain_error = difference(gained(raw), pac);
    uint8_t gain = gain_error < raw_error;
    if ((gain ? gain_error : raw_error) > BOARD_AD_CAL_MAX_RESIDUAL_MV ||
        difference(raw_error, gain_error) < BOARD_AD_CAL_MIN_ADVANTAGE_MV) {
        r->scans = 0U;
        return;
    }
    if (!r->scans || r->gain != gain || !in_stable_span(raw, &r->ad_min, &r->ad_max)) {
        r->ad_min = r->ad_max = raw;
        r->gain = gain;
        r->scans = 0U;
    }
    if (++r->scans >= BOARD_AD_CAL_SCANS) {
        s_valid |= (uint8_t)(1U << i);
        if (gain) s_gain |= (uint8_t)(1U << i);
    }
}

void monitor_cal_apply_ad(monitor_snapshot_t *snapshot, uint32_t begin_ms, uint32_t end_ms)
{
    taskENTER_CRITICAL();
    for (unsigned i = 0; i < MEMORY_MONITOR_RAIL_COUNT; ++i) {
        uint8_t bit = (uint8_t)(1U << i);
        int32_t raw = snapshot->memory.voltage_mv[i];
        snapshot->raw_voltage_mv[i] = raw;
        if (s_learn && !s_frozen && !(s_valid & bit))
            consider_rail(i, raw, (int32_t)snapshot->memory.idd[i].vbus_mv, end_ms - begin_ms, end_ms);
        if (s_gain & bit) snapshot->memory.voltage_mv[i] = gained(raw);
    }
    taskEXIT_CRITICAL();
}

static void save_task(void *argument)
{
    (void)argument;
    taskENTER_CRITICAL();
    uint8_t valid = s_valid, gain = s_gain;
    taskEXIT_CRITICAL();
    int rc = board_voltage_cal_save(valid, gain);
    taskENTER_CRITICAL();
    if (rc == FLASH_STORE_OK) s_saved = valid;
    s_storage = rc;
    s_write_state = rc == FLASH_STORE_OK ? WRITE_IDLE : WRITE_BACKOFF;
    taskEXIT_CRITICAL();
    vTaskDelete(NULL);
}

void monitor_cal_storage_poll(monitor_snapshot_t *snapshot, uint32_t now_ms)
{
    int start = 0;
    taskENTER_CRITICAL();
    snapshot->cal_valid_mask = s_valid;
    snapshot->cal_gain_mask = s_gain;
    snapshot->cal_saved_mask = s_saved;
    snapshot->cal_storage_status = s_storage;
    if (BOARD_W25_PRESENT && s_valid != s_saved && s_write_state != WRITE_BUSY &&
        s_storage != FLASH_STORE_ERR_UNSUPPORTED &&
        (s_write_state != WRITE_BACKOFF || now_ms - s_last_attempt_ms >= STORAGE_RETRY_MS)) {
        s_write_state = WRITE_BUSY;
        s_last_attempt_ms = now_ms;
        start = 1;
    }
    taskEXIT_CRITICAL();
    /* W25 擦写在临时低优先级任务内进行。监测任务立即继续采集，最多一个写者。 */
    if (start && xTaskCreate(save_task, "voltCal", 768U, NULL, tskIDLE_PRIORITY + 1U, NULL) != pdPASS) {
        taskENTER_CRITICAL();
        s_write_state = WRITE_BACKOFF;
        s_storage = FLASH_STORE_ERR_IO;
        taskEXIT_CRITICAL();
    }
}
