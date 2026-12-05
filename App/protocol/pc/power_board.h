#ifndef POWER_BOARD_H
#define POWER_BOARD_H

#include "pc_power_service.h"
#include "pwr_ctrl_state.h"

/* 这些函数由板级适配实现。取训练目标仅填 memory_type 和 mv，不访问 I2C。 */
void power_board_training_target(pc_power_target_t *target);
pwr_ctrl_result_t power_board_off(void);
pwr_ctrl_result_t power_board_set_boot(boot_mode_t mode);
pwr_ctrl_result_t power_board_training_on(const pc_power_target_t *target);
void power_board_phase_changed(const pc_power_diagnostic_t *diagnostic);

#endif
