#include "ddr_voltage.h"

const ddr_voltage_rail_t ddr_voltage_rails[DDR_RAIL_COUNT] = {
    [DDR_RAIL_VDD1] = {DDR_VDD1_FACTOR_X10, DDR_VDD1_STEP_MV, DDR_VDD1_WRITABLE_MAX_MV},
    [DDR_RAIL_VDD2] = {DDR_VDDX_FACTOR_X10, DDR_VDDX_STEP_MV, DDR_VDDX_WRITABLE_MAX_MV},
    [DDR_RAIL_VDDQ] = {DDR_VDDX_FACTOR_X10, DDR_VDDX_STEP_MV, DDR_VDDX_WRITABLE_MAX_MV},
};

const uint16_t ddr_voltage_nominal_mv[2][DDR_RAIL_COUNT] = {
    [DDR_MEMORY_LPDDR4]  = {DDR_VDD1_DEFAULT_MV, DDR_VDD2_DEFAULT_MV, DDR_LPDDR4_VDDQ_DEFAULT_MV},
    [DDR_MEMORY_LPDDR4X] = {DDR_VDD1_DEFAULT_MV, DDR_VDD2_DEFAULT_MV, DDR_VDDQ_DEFAULT_MV},
};

int ddr_voltage_code(unsigned rail, uint16_t mv)
{
    if (rail >= DDR_RAIL_COUNT) return IF_ERR;
    return tps62868_voltage_code(ddr_voltage_rails[rail].factor_x10, mv);
}

int ddr_voltage_targets_valid(const uint16_t mv[DDR_RAIL_COUNT])
{
    if (!mv) return 0;
    for (unsigned rail = 0; rail < DDR_RAIL_COUNT; ++rail) {
        if (ddr_voltage_code(rail, mv[rail]) < 0) return 0;
    }
    return 1;
}

int ddr_power_build_step_targets(ddr_memory_type_t type,
                                 const int16_t steps[DDR_RAIL_COUNT],
                                 uint16_t mv[DDR_RAIL_COUNT])
{
    if (!steps || !mv || (uint32_t)type > DDR_MEMORY_LPDDR4X)
        return IF_ERR;

    for (uint8_t rail = 0U; rail < DDR_RAIL_COUNT; rail++) {
        int32_t target = (int32_t)ddr_voltage_nominal_mv[type][rail] +
                         (int32_t)steps[rail] * ddr_voltage_rails[rail].step_mv;
        if (target < 0 || target > UINT16_MAX) return IF_ERR;
        mv[rail] = (uint16_t)target;
    }
    return ddr_voltage_targets_valid(mv) ? IF_OK : IF_ERR;
}
