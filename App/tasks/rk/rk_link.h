#ifndef RK_LINK_H
#define RK_LINK_H

#include "rk_execution.h"
#include <stdbool.h>

/* 调度前创建两个8槽队列。工作任务独占请求接收与结果发布。 */
int rk_link_prepare(void);
int rk_link_take_request(rk_request_t *request);
int rk_link_post_response(const rk_response_t *response);
int rk_link_queues_idle(void);
/* Shared by queue admission and the RK task when it consumes a request. */
int rk_link_request_valid(const rk_request_t *request);

/* RK 回显最近收到的 MCU Seq。上下界均包含，使用无符号距离允许窗口跨过零。 */
static inline bool rk_sequence_in_window(uint64_t sequence, uint64_t first, uint64_t last)
{
    return sequence - first <= last - first;
}

#endif
