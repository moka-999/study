#include "pc_power_reply.h"

static uint16_t pending_command;
static pc_power_action_t pending_action;
static bool owner_connected;

void pc_power_reply_track(uint16_t command, pc_power_action_t action)
{
    pending_command = command;
    pending_action = action;
    owner_connected = true;
}

bool pc_power_reply_pending(void)
{
    return pending_command != 0U;
}
void pc_power_reply_disconnect(void)
{
    owner_connected = false;
}
void pc_power_reply_cancel(void)
{
    pending_command = 0U;
}

void pc_power_reply_drain_disconnected(void)
{
    business_error_t error;
    if (pending_command && !owner_connected && pc_power_service_take(pending_action, &error)) pending_command = 0U;
}

uint16_t pc_power_reply_take(business_error_t *error)
{
    if (!pending_command || !owner_connected || !pc_power_service_take(pending_action, error)) return 0U;
    uint16_t command = pending_command;
    pending_command = 0U;
    return command;
}
