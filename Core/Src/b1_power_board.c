/* B1 电源编排端口，在原监测锁和 RK 任务上下文上执行。 */
#include "power_board.h"
#include "app_clock.h"
#include "main.h"
#include "monitor_task.h"
#include "ddr_power.h"
#if defined(B1_RK_UART)
#include "pc_trace.h"
#include "rk_task_control.h"
#endif

uint32_t app_now_ms(void)
{
    return HAL_GetTick();
}

void power_board_training_target(pc_power_target_t *target)
{
    target->memory_type = ddr_power_get_memory_type();
    for (unsigned rail = 0; rail < DDR_RAIL_COUNT; ++rail) target->mv[rail] = ddr_power_get_training_mv(rail);
}

pwr_ctrl_result_t power_board_off(void)
{
    return monitor_request_power_off(app_now_ms());
}

pwr_ctrl_result_t power_board_set_boot(boot_mode_t mode)
{
    monitor_boot_result_t result = monitor_set_boot_mode(mode);
    if (result == MONITOR_BOOT_OK) return PWR_CTRL_OK;
    return result == MONITOR_BOOT_ERR_BUSY ? PWR_CTRL_ERR_RESOURCE_BUSY : PWR_CTRL_ERR_FAULT;
}

pwr_ctrl_result_t power_board_training_on(const pc_power_target_t *target)
{
#if defined(B1_RK_UART)
    rk_link_manual_frequency(target->manual_boot ? target->manual_frequency : -1);
#endif
    pwr_ctrl_result_t result = monitor_request_training_power_on(target->memory_type, target->mv, app_now_ms());
#if defined(B1_RK_UART)
    /* 成功受理新的上电操作后才布防；复用配置不会经过这里。 */
    if (result == PWR_CTRL_OK) rk_timing_readback_arm(target->timing_writes_pending);
#endif
    return result;
}

void power_board_phase_changed(const pc_power_diagnostic_t *diagnostic)
{
#if defined(B1_RK_UART)
    pc_trace_power_phase(diagnostic);
#else
    (void)diagnostic;
#endif
}
