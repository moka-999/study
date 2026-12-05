/* Shared asynchronous OFF transaction for the PC, station and console. */
#ifndef TEST_STOP_H
#define TEST_STOP_H
#include "test_execution.h"

int test_stop_poll(const test_sink_t *sink);
bool test_stop_failed(void);
void test_stop_disconnected(void);

/* The executor invalidates current work at admission and releases it after OFF and RK cleanup. */
void test_execution_cancel(bool closing_round);
void test_execution_stopped(void);
business_error_t test_execution_stop_round(bool *pending);
#endif
