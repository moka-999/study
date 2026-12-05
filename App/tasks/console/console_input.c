#include "console_input.h"
#include <string.h>

static const char escape[] = CONSOLE_RK_ESCAPE;

void console_input_select_rk(console_input_t *input)
{
    input->line_start = 1U;
    input->escape_length = 0U;
}

void console_input_gap(console_input_t *input)
{
    input->length = 0U;
    input->escape_length = 0U;
    input->skip_lf = 0U;
    input->discard = 1U;
}

static const char *rk_byte(console_input_t *input, uint8_t byte, int newline, uint8_t *forward, size_t *forward_length)
{
    if (input->line_start) {
        if (byte == 0x03U) {
            input->escape_length = 0U;
        } else if ((byte == 0x08U || byte == 0x7FU) && input->escape_length) {
            --input->escape_length;
            return NULL;
        } else if (newline && input->escape_length == CONSOLE_RK_PREFIX_MAX) {
            input->escape_length = 0U;
            input->skip_lf = byte == '\r';
            return escape;
        } else if (input->escape_length < CONSOLE_RK_PREFIX_MAX && byte == (uint8_t)escape[input->escape_length]) {
            ++input->escape_length;
            return NULL;
        } else {
            if (forward) {
                memcpy(forward + *forward_length, escape, input->escape_length);
                *forward_length += input->escape_length;
            }
            input->escape_length = 0U;
        }
    }
    if (forward) forward[(*forward_length)++] = byte;
    input->line_start = newline || byte == 0x03U;
    return NULL;
}

const char *console_input_feed(console_input_t *input, int rk, uint8_t byte, uint8_t *forward, size_t *forward_length)
{
    int newline = byte == '\r' || byte == '\n';
    if (input->skip_lf) {
        input->skip_lf = 0U;
        if (byte == '\n') return NULL;
    }
    if (input->discard) {
        if (!newline) return NULL;
        input->length = input->discard = 0U;
        input->line_start = 1U;
        input->skip_lf = byte == '\r';
        return rk ? NULL : "";
    }
    if (rk) return rk_byte(input, byte, newline, forward, forward_length);
    if (newline) {
        input->skip_lf = byte == '\r';
        if (!input->length) return NULL;
        input->command[input->length] = '\0';
        input->length = 0U;
        return input->command;
    }
    if (byte < 0x20U || byte > 0x7EU || input->length == sizeof(input->command) - 1U) input->discard = 1U;
    else input->command[input->length++] = (char)byte;
    return NULL;
}
