#ifndef MONITOR_DIAGNOSTICS_H
#define MONITOR_DIAGNOSTICS_H

#include "ad7124.h"

/* 监测任务最近一次发布时的器件状态；OFF时ready=0属于正常未启动。
 * adc_last_error保留历史非零ERROR，pac_last_error可能被后续操作覆盖；
 * 不能仅凭历史错误码判定当前采样有效，须结合最新快照valid_mask。 */
typedef struct {
    uint8_t adc_ready;
    uint8_t pac_ready;
    uint8_t adc_id;
    uint8_t pac_last_error;
    uint32_t adc_last_error;
    uint32_t adc_error_read; /* 最近ERROR读取值，不代表实时引脚电压。 */
    ad7124_init_stage_t adc_init_stage;
    int adc_init_result;
    uint8_t adc_init_channel;
    uint8_t adc_status;
    ad7124_cal_snapshot_t adc_cal_snapshot;
} monitor_diagnostics_t;

/* 只复制RAM，1成功/0空指针；尚未发布为全零。不加总线锁、不初始化或访问器件。 */
int monitor_get_diagnostics(monitor_diagnostics_t *out);

#endif
