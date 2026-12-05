#ifndef CONSOLE_INPUT_H
#define CONSOLE_INPUT_H

#include <stddef.h>
#include <stdint.h>

#define CONSOLE_COMMAND_CAPACITY 32U
#define CONSOLE_RK_ESCAPE "log mcu"
#define CONSOLE_RK_PREFIX_MAX (sizeof(CONSOLE_RK_ESCAPE) - 1U)

typedef struct {
    char command[CONSOLE_COMMAND_CAPACITY];
    uint8_t length, discard, line_start, escape_length, skip_lf;
} console_input_t;

void console_input_select_rk(console_input_t *input);
void console_input_gap(console_input_t *input);
/* Returns NULL until a line completes and an empty string on a discarded MCU line.
 * Only the RK input owner supplies forward storage. A batch of N bytes can append
 * at most N + CONSOLE_RK_PREFIX_MAX bytes, including a prefix held from before. */
const char *console_input_feed(console_input_t *input, int rk, uint8_t byte, uint8_t *forward, size_t *forward_length);
#endif
