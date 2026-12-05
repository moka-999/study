#include "pc_command_response.h"
#include "pc_command.h"
#include <stdio.h>
#include <string.h>

/* Wire tokens contain only ASCII letters and digits. Reject unexpected text before
 * interpolation so the maintenance port can report failures even with an exhausted heap. */
static bool is_token(const char *text)
{
    static const char alphabet[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    return text && *text && text[strspn(text, alphabet)] == '\0';
}

int pc_command_response_build(const pc_command_result_t *result, uint32_t sequence,
                              uint8_t *wire, size_t capacity, uint32_t *length)
{
    char json[256];
    char index_field[32] = "";
    char error_field[64] = "";
    if (!length) return -1;
    *length = 0;
    if (!result || !is_token(result->status) || (result->error && !is_token(result->error)))
        return -1;
    if (result->error) {
        int n = snprintf(error_field, sizeof(error_field), ",\"errorCode\":\"%s\"", result->error);
        if (n < 0 || (size_t)n >= sizeof(error_field)) return -1;
    }
    if (result->null_index) {
        strcpy(index_field, ",\"algorithmIndex\":null");
    } else if (result->index) {
        snprintf(index_field, sizeof(index_field), ",\"algorithmIndex\":%lu", (unsigned long)*result->index);
    }

    int n = snprintf(json, sizeof(json),
                     "{\"requestCommandId\":%u,\"status\":\"%s\"%s%s}",
                     (unsigned)result->request_command, result->status, error_field, index_field);
    if (n < 0 || (size_t)n >= sizeof(json)) return -1;
    return pc_protocol_build_response(PC_COMMAND_COMMAND_RESP, sequence, (const uint8_t *)json,
                                      (uint32_t)n, wire, capacity, length);
}

pc_dispatch_result_t pc_command_reply(uint16_t command, uint32_t sequence, const char *status,
                                      const char *error, const uint32_t *index,
                                      pc_dispatch_response_t *response)
{
    if (!response) return PC_DISPATCH_ERROR;
    const pc_command_result_t result = {
        .request_command = command, .status = status, .error = error,
        .index = (command == PC_COMMAND_START_TEST || command == PC_COMMAND_PARA_START) ? index : NULL,
        .null_index = command == PC_COMMAND_SLT_START || command == PC_COMMAND_SLT_RESULT
    };
    response->request_command = command;
    response->command_id = PC_COMMAND_COMMAND_RESP;
    return pc_command_response_build(&result, sequence, response->data, sizeof(response->data),
                                     &response->length) == 0
               ? PC_DISPATCH_RESPONSE_READY : PC_DISPATCH_ERROR;
}
