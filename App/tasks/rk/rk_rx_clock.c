#include "state_machine.h"
#include "FreeRTOS.h"
#include "task.h"

int tlv_sm_feed(tlv_sm_t *sm, uint8_t byte)
{
    return tlv_sm_feed_at(sm, byte, xTaskGetTickCount(), pdMS_TO_TICKS(RK_BYTE_TIMEOUT_MS));
}

int tlv_sm_check_timeout(tlv_sm_t *sm, uint32_t timeout_ms)
{
    return tlv_sm_expire_at(sm, xTaskGetTickCount(), pdMS_TO_TICKS(timeout_ms));
}
