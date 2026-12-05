#ifndef PC_DEVICE_COMMANDS_H
#define PC_DEVICE_COMMANDS_H
#include "pc_response.h"

/* Device handlers are registered in the same command table as the test commands. */
typedef pc_dispatch_result_t pc_device_handler_t(const pc_protocol_frame_t *request, uint32_t sequence,
                                                 const cJSON *fields, pc_dispatch_response_t *response);
pc_device_handler_t pc_device_handle_query_power_status;
pc_device_handler_t pc_device_handle_power_on;
pc_device_handler_t pc_device_handle_power_off;
pc_device_handler_t pc_device_handle_reset_rk;
pc_device_handler_t pc_device_handle_set_boot_mode;
pc_device_handler_t pc_device_handle_query_boot_mode;
pc_device_handler_t pc_device_handle_set_ddr_config;
pc_device_handler_t pc_device_handle_query_power_monitor;
#endif
