#ifndef HANDOFF_BRIDGE_H
#define HANDOFF_BRIDGE_H

#include "serial_net.h"

/* The TCP/IP callback owns address changes; the RK task consumes the frame queue. */
int handoff_bridge_attached(void);
int handoff_bridge_withdraw(void);
int handoff_bridge_restore(void);
int handoff_bridge_drained(void);
void handoff_bridge_address(uint8_t ip[4], uint8_t mac[6]);
void handoff_bridge_hello(sn_frame_t *reply);
void handoff_bridge_set_active(int active);
void handoff_bridge_clear_rx(void);
uint8_t handoff_bridge_transmit(const sn_frame_t *request);
void handoff_bridge_poll(sn_frame_t *reply);

#endif
