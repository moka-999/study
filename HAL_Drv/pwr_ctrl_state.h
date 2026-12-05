#ifndef PWR_CTRL_STATE_H
#define PWR_CTRL_STATE_H

#include <stdint.h>

typedef enum {
    PWR_CTRL_STATE_OFF = 0,
    PWR_CTRL_STATE_WAIT_FIRST_RAIL,
    PWR_CTRL_STATE_WAIT_SECOND_RAIL,
    PWR_CTRL_STATE_ON,
    PWR_CTRL_STATE_WAIT_SECOND_RAIL_OFF,
    PWR_CTRL_STATE_FAULT,
} pwr_ctrl_state_t;

typedef enum {
    PWR_CTRL_OK = 0,
    PWR_CTRL_ERR_PARAM = -1,
    PWR_CTRL_ERR_NOT_CONFIGURED = -2,
    PWR_CTRL_ERR_BUSY = -3,
    PWR_CTRL_ERR_FAULT = -4,
    PWR_CTRL_ERR_RESOURCE_BUSY = -5,
} pwr_ctrl_result_t;

pwr_ctrl_state_t pwr_ctrl_get_state(void);
uint8_t pwr_ctrl_is_configured(void);

#endif
