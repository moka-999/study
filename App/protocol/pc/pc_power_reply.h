#ifndef PC_POWER_REPLY_H
#define PC_POWER_REPLY_H
#include "pc_power_service.h"
#include <stdbool.h>

/* One asynchronous PC power reply, owned by the connection that started it. */
void pc_power_reply_track(uint16_t command, pc_power_action_t action);
bool pc_power_reply_pending(void);
void pc_power_reply_disconnect(void);
void pc_power_reply_cancel(void);
void pc_power_reply_drain_disconnected(void);
uint16_t pc_power_reply_take(business_error_t *error);
#endif
