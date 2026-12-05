#ifndef RK_LINK_H
#define RK_LINK_H

#include "rk_execution.h"
#include "FreeRTOS.h"
#include "queue.h"
#include <stdbool.h>

/* 启动阶段建立的8槽队列；业务请用下面的接口，不直接清空或覆盖队列。 */
extern QueueHandle_t rkRequestQueue;
extern QueueHandle_t rkResponseQueue;
/* Shared by queue admission and the RK task when it consumes a request. */
int rk_link_request_valid(const rk_request_t *request);

/* RK 回显最近收到的 MCU Seq。上下界均包含，使用无符号距离允许窗口跨过零。 */
static inline bool rk_sequence_in_window(uint64_t sequence, uint64_t first, uint64_t last)
{
    return sequence - first <= last - first;
}

#endif
