#ifndef TEST_SHMOO_PLAN_H
#define TEST_SHMOO_PLAN_H

#include "test_types.h"
#include "pc_power_service.h"
#include "rk_execution.h"

enum { PC_SHMOO_MIN_AXES = 2, PC_SHMOO_MAX_AXES = 3 };

typedef struct {
    uint64_t min, max, step, current; /* Y以频点表索引递增，X/Z直接保存设定值。 */
    uint8_t field;                    /* 三个电源轨之后为PC时序字段表序号，最后一项是Freq。 */
} pc_shmoo_axis_t;

typedef struct {
    const rk_command_descriptor_t *algorithm; /* 请求JSON释放后目录项仍有效。 */
    ddr_memory_type_t memory_type;            /* 本次冷启动的颗粒类型；旧计划缺省LPDDR4X。 */
    uint8_t axis_count;
    pc_shmoo_axis_t axes[PC_SHMOO_MAX_AXES]; /* 固定顺序为x、y、z。 */
} pc_shmoo_plan_t;

/* 返回实际坐标值，用于下发、上报及调试显示。Y为MHz，-1表示默认启动频率。 */
int64_t pc_shmoo_axis_value(const pc_shmoo_axis_t *axis);

/* 在调用方提供的基准电源和时序上覆盖当前点，不访问板级硬件。 */
void pc_shmoo_apply(const pc_shmoo_plan_t *plan, pc_power_target_t *target, pc_timing_parameters_t *timing);

/* x轴变化最快，最后一个点仍可组包；advance在末点保持原位。 */
int pc_shmoo_is_last(const pc_shmoo_plan_t *plan);
void pc_shmoo_advance(pc_shmoo_plan_t *plan);

#endif
