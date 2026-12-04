/* B1 三路 AD 分别以标称供电下的 PAC 稳态读数校准倍率；只修正测量值。 */
#include "monitor_voltage_cal.h"
#include "board_adc_config.h"
#include "board_storage_config.h"
#include "flash_bsp.h"
#include "flash_layout.h"
#include "voltage_cal_gain.h"
#include "FreeRTOS.h"
#include "task.h"
#include <string.h>

#define RAIL_MASK ((1U << MEMORY_MONITOR_RAIL_COUNT) - 1U)
#define PAC_MAX_GAP_MS 100U
#define PAC_MIN_SCAN_SAMPLES 4U
#define AD_MAX_SCAN_MS 500U
#define STORAGE_RETRY_MS 30000U

_Static_assert(MEMORY_MONITOR_RAIL_COUNT == VOLTAGE_CAL_RAILS, "校准存储与采样轨数必须一致");
_Static_assert(BOARD_AD_CAL_LEARN_SCANS % 2U == 1U && BOARD_AD_CAL_VERIFY_SCANS > 0U &&
               BOARD_AD_CAL_LEARN_SCANS + BOARD_AD_CAL_VERIFY_SCANS < UINT8_MAX,
               "取中位数需要奇数组，有效扫描总数须能存入单字节");

enum {
    CAL_WAITING, CAL_COLLECTING, CAL_VERIFYING, CAL_CONFIRMED, CAL_NON_NOMINAL,
    CAL_UNSTABLE, CAL_OUT_OF_RANGE, CAL_VERIFY_FAILED, CAL_FROZEN, CAL_STORAGE_BLOCKED
};

const char *monitor_cal_reason_name(uint8_t reason)
{
    static const char *const names[] = {
        "waiting", "collecting", "verifying", "confirmed", "nonNominal", "unstable",
        "outOfRange", "verifyFailed", "frozen", "storageBlocked"
    };
    return reason < sizeof(names) / sizeof(names[0]) ? names[reason] : "unknown";
}

typedef struct {
    int32_t pac_min, pac_max, ad_min, ad_max;
    uint16_t sorted_ratios[BOARD_AD_CAL_LEARN_SCANS]; /* 每单位为 0.0001 倍。 */
    uint8_t scans, raw_within_tolerance, reason;
} rail_candidate_t;

/* 跟踪一次 AD 扫描期间的瞬时电压范围，识别突变；增益的参考值来自 VBUSn_AVG。 */
typedef struct {
    uint32_t min_mv, max_mv;
} pac_rail_window_t;

static struct {
    pac_rail_window_t rail[MEMORY_MONITOR_RAIL_COUNT];
    uint32_t first_ms, last_ms;
    uint16_t count;
} s_pac;
static rail_candidate_t s_rails[MEMORY_MONITOR_RAIL_COUNT];
static uint16_t s_gain[MEMORY_MONITOR_RAIL_COUNT];
static uint8_t s_valid, s_saved, s_frozen, s_learn;
static enum { WRITE_IDLE, WRITE_BUSY, WRITE_BACKOFF } s_write_state;
static uint32_t s_last_attempt_ms;
static int s_storage = FLASH_STORE_ERR_NOT_FOUND;

static void reset_candidates_locked(void)
{
    memset(s_rails, 0, sizeof(s_rails));
    s_pac.count = 0U;
}

void monitor_cal_reset_candidates(void)
{
    taskENTER_CRITICAL();
    reset_candidates_locked();
    taskEXIT_CRITICAL();
}

void monitor_voltage_cal_freeze(int freeze)
{
    taskENTER_CRITICAL();
    if (s_frozen != (freeze != 0)) {
        s_frozen = freeze != 0;
        reset_candidates_locked();
    }
    taskEXIT_CRITICAL();
}

void monitor_cal_load(void)
{
    uint8_t valid = 0U;
    uint16_t gains[MEMORY_MONITOR_RAIL_COUNT];
    int rc = board_voltage_cal_load(&valid, gains);
    taskENTER_CRITICAL();
    reset_candidates_locked();
    s_valid = s_saved = rc == FLASH_STORE_OK ? valid : 0U;
    for (unsigned i = 0; i < MEMORY_MONITOR_RAIL_COUNT; ++i)
        s_gain[i] = s_valid & (1U << i) ? gains[i] : VOLTAGE_CAL_GAIN_ONE;
    s_storage = rc;
    s_learn = rc == FLASH_STORE_OK || rc == FLASH_STORE_ERR_NOT_FOUND || rc == FLASH_STORE_ERR_CORRUPT;
    taskEXIT_CRITICAL();
}

/* 跟踪连续独立扫描之间的极差，输入为每次的 AD 读数或 PAC 均值。 */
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
        int valid = (sample->valid_mask & MEMORY_MONITOR_VALID_IDD) != 0U;
        if (!valid || now_ms - s_pac.last_ms > PAC_MAX_GAP_MS || s_pac.count == UINT16_MAX)
            reset_candidates_locked();
        if (valid) {
            if (!s_pac.count) s_pac.first_ms = now_ms;
            for (unsigned i = 0; i < MEMORY_MONITOR_RAIL_COUNT; ++i) {
                uint32_t mv = sample->idd[i].vbus_mv;
                pac_rail_window_t *p = &s_pac.rail[i];
                if (!s_pac.count) {
                    p->min_mv = p->max_mv = mv;
                } else {
                    if (mv < p->min_mv) p->min_mv = mv;
                    if (mv > p->max_mv) p->max_mv = mv;
                }
            }
            ++s_pac.count;
            s_pac.last_ms = now_ms;
        }
    }
    taskEXIT_CRITICAL();
}

int monitor_cal_needs_pac_avg(void)
{
    taskENTER_CRITICAL();
    int needed = s_learn && !s_frozen && s_valid != RAIL_MASK && s_pac.count >= PAC_MIN_SCAN_SAMPLES;
    taskEXIT_CRITICAL();
    return needed;
}

static int32_t difference(int32_t a, int32_t b) { return a > b ? a - b : b - a; }

/* 输入为 AD 单极性换算后的 0..AVDD mV，只在此处按万分比四舍五入一次。 */
static int32_t gained(int32_t raw, uint16_t gain)
{
    return (raw * (int32_t)gain + (int32_t)VOLTAGE_CAL_GAIN_ONE / 2) / (int32_t)VOLTAGE_CAL_GAIN_ONE;
}

static uint8_t consider_rail(unsigned i, int32_t raw, uint16_t nominal, const uint16_t *pac_avg_mv,
                             uint32_t begin_ms, uint32_t end_ms)
{
    rail_candidate_t *r = &s_rails[i];
    const pac_rail_window_t *p = &s_pac.rail[i];
    if (nominal == 0U) {
        r->scans = 0U;
        return CAL_NON_NOMINAL;
    }
    if (!pac_avg_mv || s_pac.count < PAC_MIN_SCAN_SAMPLES || end_ms - s_pac.last_ms > PAC_MAX_GAP_MS) {
        r->scans = 0U;
        return CAL_WAITING;
    }
    int32_t pac = pac_avg_mv[i];
    if (difference(pac, nominal) * 100U > nominal * BOARD_AD_CAL_NOMINAL_PERCENT ||
        difference((int32_t)p->min_mv, nominal) * 100U > nominal * BOARD_AD_CAL_NOMINAL_PERCENT ||
        difference((int32_t)p->max_mv, nominal) * 100U > nominal * BOARD_AD_CAL_NOMINAL_PERCENT) {
        r->scans = 0U;
        return CAL_NON_NOMINAL;
    }
    if (end_ms - begin_ms > AD_MAX_SCAN_MS || s_pac.first_ms != begin_ms ||
        p->max_mv - p->min_mv > BOARD_AD_CAL_PAC_RAW_SPAN_MV) {
        r->scans = 0U;
        return CAL_UNSTABLE;
    }
    if (r->scans == 0U) {
        r->pac_min = r->pac_max = pac;
        r->ad_min = r->ad_max = raw;
        r->raw_within_tolerance = 0U;
    } else if (!in_stable_span(raw, &r->ad_min, &r->ad_max) ||
               !in_stable_span(pac, &r->pac_min, &r->pac_max)) {
        r->scans = 0U;
        return CAL_UNSTABLE;
    }
    /* PAC 已在标称±5%内。超界样本废弃整个窗口，禁止把异常截成边界系数。 */
    uint32_t ratio = raw > 0 ? ((uint32_t)pac * VOLTAGE_CAL_GAIN_ONE + (uint32_t)raw / 2U) /
                               (uint32_t)raw : 0U;
    if (ratio < VOLTAGE_CAL_GAIN_MIN || ratio > VOLTAGE_CAL_GAIN_MAX) {
        r->scans = 0U;
        return CAL_OUT_OF_RANGE;
    }
    int32_t raw_error = difference(raw, pac);
    if (r->scans < BOARD_AD_CAL_LEARN_SCANS) {
        if (raw_error <= BOARD_AD_CAL_MAX_RESIDUAL_MV) ++r->raw_within_tolerance;
        /* 比值按序插入，中间一项为中位数；验证样本不会再改变候选。 */
        unsigned pos = r->scans;
        while (pos > 0 && r->sorted_ratios[pos - 1U] > ratio) {
            r->sorted_ratios[pos] = r->sorted_ratios[pos - 1U];
            --pos;
        }
        r->sorted_ratios[pos] = (uint16_t)ratio;
        return ++r->scans == BOARD_AD_CAL_LEARN_SCANS ? CAL_VERIFYING : CAL_COLLECTING;
    }
    uint16_t gain = r->raw_within_tolerance > BOARD_AD_CAL_LEARN_SCANS / 2U ?
                    VOLTAGE_CAL_GAIN_ONE : r->sorted_ratios[BOARD_AD_CAL_LEARN_SCANS / 2U];
    int32_t residual = difference(gained(raw, gain), pac);
    if (residual > BOARD_AD_CAL_MAX_RESIDUAL_MV ||
        (gain != VOLTAGE_CAL_GAIN_ONE && (raw_error <= BOARD_AD_CAL_MAX_RESIDUAL_MV ||
                                          raw_error - residual < BOARD_AD_CAL_MIN_ADVANTAGE_MV))) {
        r->scans = 0U;
        return CAL_VERIFY_FAILED;
    }
    if (++r->scans < BOARD_AD_CAL_LEARN_SCANS + BOARD_AD_CAL_VERIFY_SCANS) return CAL_VERIFYING;
    s_gain[i] = gain;
    s_valid |= (uint8_t)(1U << i);
    return CAL_CONFIRMED;
}

void monitor_cal_apply_ad(monitor_snapshot_t *snapshot, uint32_t begin_ms, uint32_t end_ms,
                          const uint16_t nominal_mv[MEMORY_MONITOR_RAIL_COUNT],
                          const uint16_t pac_avg_mv[MEMORY_MONITOR_RAIL_COUNT])
{
    taskENTER_CRITICAL();
    for (unsigned i = 0; i < MEMORY_MONITOR_RAIL_COUNT; ++i) {
        uint8_t bit = (uint8_t)(1U << i);
        int32_t raw = snapshot->memory.voltage_mv[i];
        snapshot->raw_voltage_mv[i] = raw;
        if (s_learn && !s_frozen && !(s_valid & bit))
            s_rails[i].reason = consider_rail(i, raw, nominal_mv ? nominal_mv[i] : 0U,
                                              pac_avg_mv, begin_ms, end_ms);
        if (s_valid & bit) snapshot->memory.voltage_mv[i] = gained(raw, s_gain[i]);
    }
    s_pac.count = 0U; /* 每次扫描独立配对，验证阶段也必须使用全新的 PAC 读数。 */
    taskEXIT_CRITICAL();
}

static void save_task(void *argument)
{
    (void)argument;
    taskENTER_CRITICAL();
    uint8_t valid = s_valid;
    uint16_t gains[MEMORY_MONITOR_RAIL_COUNT];
    memcpy(gains, s_gain, sizeof(gains));
    taskEXIT_CRITICAL();
    int rc = board_voltage_cal_save(valid, gains);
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
    memcpy(snapshot->cal_gain, s_gain, sizeof(s_gain));
    for (unsigned i = 0; i < MEMORY_MONITOR_RAIL_COUNT; ++i) {
        if (s_valid & (1U << i)) snapshot->cal_reason[i] = CAL_CONFIRMED;
        else if (!s_learn) snapshot->cal_reason[i] = CAL_STORAGE_BLOCKED;
        else if (s_frozen) snapshot->cal_reason[i] = CAL_FROZEN;
        else snapshot->cal_reason[i] = s_rails[i].reason;
    }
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
