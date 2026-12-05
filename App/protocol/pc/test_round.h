/* Single TCP-owner lifecycle of a PC test round and its 010D report. */
#ifndef TEST_ROUND_H
#define TEST_ROUND_H

#include "test_execution.h"

bool test_round_active(void);
bool test_round_offline(void);
void test_round_resume(void);
void test_round_suspend(void);
void test_round_close(bool completed);
void test_round_select_boot(bool cold_boot, uint32_t accepted_ms);
bool test_round_chips_sent(void);
int test_round_poll_chips(const test_sink_t *sink);

#endif
