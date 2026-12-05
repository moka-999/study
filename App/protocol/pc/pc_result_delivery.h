#ifndef PC_RESULT_DELIVERY_H
#define PC_RESULT_DELIVERY_H
#include <stdbool.h>
#include <stdint.h>

struct pc_dispatch_response;
/* Only 0105/0109 are retained. All calls run in the single 8888 business context. */
bool pc_result_pending(void);
void pc_result_capture(const struct pc_dispatch_response *response);
void pc_result_sent(uint16_t command);
void pc_result_acked(void);
void pc_result_disconnected(void);
void pc_result_cancel(void);
int pc_result_replay(uint32_t new_sequence, struct pc_dispatch_response *response);
#endif
