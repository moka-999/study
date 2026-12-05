#ifndef CONSOLE_TEST_COMMANDS_H
#define CONSOLE_TEST_COMMANDS_H
#include <stdbool.h>

/* Only the business task services diagnostic commands, including while 8888 is disconnected. */
void console_test_poll(void);
bool console_test_take_stop(void);
bool console_test_power_pending(void);
void console_test_cancel_power(void);
#endif
