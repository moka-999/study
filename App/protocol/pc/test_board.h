#ifndef TEST_BOARD_H
#define TEST_BOARD_H

#include "test_types.h"
#include <stdbool.h>

extern const uint32_t test_chip_info_timeout_ms;
extern const bool test_slt_supported;
pc_timing_parameters_t test_board_timing(const pc_timing_parameters_t *requested);
bool test_board_round_lights(uint32_t failed_mask, int beginning);
int test_board_update_modes(bool round_active, uint8_t mask, const uint8_t modes[3]);
void test_board_clear_lights(void);

bool test_board_site_matches(const pc_site_config_t *config);
void test_board_apply_site_outputs(uint8_t enabled, uint8_t mirror_mask);

#endif
