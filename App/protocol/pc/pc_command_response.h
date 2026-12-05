#ifndef PC_COMMAND_RESPONSE_H
#define PC_COMMAND_RESPONSE_H

#include "pc_dispatch.h"
#include <stdbool.h>

/* All pointers are borrowed during encoding. Status and error are firmware-defined tokens. */
typedef struct {
    uint16_t request_command;
    const char *status;
    const char *error;
    const uint32_t *index;
    bool null_index;
} pc_command_result_t;

/* Build a complete 0006 frame. On failure, length is zero. */
int pc_command_response_build(const pc_command_result_t *result, uint32_t sequence,
                              uint8_t *wire, size_t capacity, uint32_t *length);

/* Business port also records the request for tracing and applies the SLT null-index rule. */
pc_dispatch_result_t pc_command_reply(uint16_t command, uint32_t sequence, const char *status,
                                      const char *error, const uint32_t *index,
                                      pc_dispatch_response_t *response);

#endif
