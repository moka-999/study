#ifndef B1_BOARD_INIT_H
#define B1_BOARD_INIT_H

/* Establish the clock, safe power state and early diagnostic UART first. */
void b1_board_begin(void);
/* Bring up the buses, configured storage, watchdog and board identity before the scheduler. */
void b1_board_init_devices(void);

#endif
