#include "pc_result_delivery.h"
#include "pc_response.h"
#include "pc_command.h"

/* The same frozen body survives send failure and disconnect until the peer ACKs
 * the whole PDU on the active connection, or a business command cancels it. */
static pc_dispatch_response_t retained;
static enum { EMPTY, CAPTURED, QUEUED, REPLAY } state;

bool pc_result_pending(void)
{
    return state != EMPTY;
}

void pc_result_capture(const pc_dispatch_response_t *response)
{
    if (pc_result_pending() ||
        (response->command_id != PC_COMMAND_TEST_RESULT_REPORT && response->command_id != PC_COMMAND_PARA_RESULT))
        return;
    retained = *response;
    state = CAPTURED;
}

void pc_result_sent(uint16_t command)
{
    if (pc_result_pending() && command == retained.command_id) state = QUEUED;
}

void pc_result_acked(void)
{
    if (state == QUEUED) state = EMPTY;
}

void pc_result_disconnected(void)
{
    if (pc_result_pending()) state = REPLAY;
}

void pc_result_cancel(void)
{
    state = EMPTY;
}

int pc_result_replay(uint32_t new_sequence, pc_dispatch_response_t *response)
{
    if (state != REPLAY || !response) return PC_DISPATCH_NO_RESPONSE;
    response->result_index = retained.result_index;
    return pc_response_pack(retained.command_id, new_sequence, retained.data + PC_PROTOCOL_HEADER_SIZE,
                            retained.length - PC_PROTOCOL_HEADER_SIZE, response);
}
