#ifndef DDR_VOLTAGE_H
#define DDR_VOLTAGE_H

#include "tps62868.h"

#define DDR_RAIL_VDD1   0
#define DDR_RAIL_VDD2   1
#define DDR_RAIL_VDDQ   2
#define DDR_RAIL_COUNT  3

/* 各轨默认目标电压 (mV) */
#define DDR_VDD1_DEFAULT_MV  1800
#define DDR_VDD2_DEFAULT_MV  1100
#define DDR_VDDQ_DEFAULT_MV  600
#define DDR_LPDDR4_VDDQ_DEFAULT_MV 1100

/*
 * TPS寄存器的物理可写范围。VDD1使用×2器件，原生分辨率为10mV；
 * VDD2/VDDQ使用×1器件，原生分辨率为5mV。上层steps直接使用各轨原生步进。
 * 这些上限是“芯片能写”而不是“DDR安全”上限，极端值可能永久损坏被测器件。
 */
#define DDR_VDD1_FACTOR_X10      TPS62868_FACTOR_2X0
#define DDR_VDDX_FACTOR_X10      TPS62868_FACTOR_1X0
#define DDR_VDD1_STEP_MV         (TPS62868_BASE_STEP_MV * DDR_VDD1_FACTOR_X10 / 10U)
#define DDR_VDDX_STEP_MV         (TPS62868_BASE_STEP_MV * DDR_VDDX_FACTOR_X10 / 10U)
#define DDR_VDD1_WRITABLE_MIN_MV (TPS62868_BASE_MIN_MV * DDR_VDD1_FACTOR_X10 / 10U)
#define DDR_VDD1_WRITABLE_MAX_MV (TPS62868_BASE_MAX_MV * DDR_VDD1_FACTOR_X10 / 10U)
#define DDR_VDDX_WRITABLE_MIN_MV (TPS62868_BASE_MIN_MV * DDR_VDDX_FACTOR_X10 / 10U)
#define DDR_VDDX_WRITABLE_MAX_MV (TPS62868_BASE_MAX_MV * DDR_VDDX_FACTOR_X10 / 10U)

/*
 * 被测器件类型只影响VDDQ标称值：LPDDR4为1.1V，LPDDR4X为0.6V。
 * VDD1/VDD2分别保持1.8V/1.1V。
 */
typedef enum {
    DDR_MEMORY_LPDDR4 = 0,
    DDR_MEMORY_LPDDR4X,
} ddr_memory_type_t;

/* 按 DDR_RAIL_* 索引。倍率决定 TPS 编码、可写上限和每档毫伏数。 */
typedef struct {
    uint8_t factor_x10;
    uint16_t step_mv;
    uint16_t max_mv;
} ddr_voltage_rail_t;

extern const ddr_voltage_rail_t ddr_voltage_rails[DDR_RAIL_COUNT];
extern const uint16_t ddr_voltage_nominal_mv[2][DDR_RAIL_COUNT];

/* 指定轨的 VOUT 码 (0..255)；无此轨或目标不可精确编码时返回 IF_ERR。 */
int ddr_voltage_code(unsigned rail, uint16_t mv);

/* 全部三轨均可精确编码时返回 1。NULL 或任一越界/非整档目标返回 0。 */
int ddr_voltage_targets_valid(const uint16_t mv[DDR_RAIL_COUNT]);

/**
 * @brief 按各轨原生步进计算标称值加档位后的目标，检查能否精确编码。
 * @param[in] type DDR_MEMORY_LPDDR4或DDR_MEMORY_LPDDR4X。
 * @param[in] steps 非NULL、至少3项，顺序为VDD1/VDD2/VDDQ，每档分别10/5/5mV。
 *                 0为标称值，正数升压、负数降压，不在当前电压上累加。
 * @param[out] mv 非NULL、至少3项，单位mV；失败时可能已部分或全部写入。
 * @return IF_OK三个目标可写；IF_ERR参数、算术范围或编码步进不合法。
 * @note 纯计算，不写硬件；TPS可写范围不代表DDR安全范围。
 */
int  ddr_power_build_step_targets(ddr_memory_type_t type,
                                  const int16_t steps[DDR_RAIL_COUNT],
                                  uint16_t mv[DDR_RAIL_COUNT]);

#endif
