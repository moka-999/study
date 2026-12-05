#ifndef TEST_TRACE_H
#define TEST_TRACE_H

#include <stdint.h>
#include <stddef.h>

struct rk_final_result;
/* 格式化已解析的RK结果，含毫秒耗时、两颗判定及原始失败地址，供业务日志和调试端共用。 */
void pc_trace_format_result(const struct rk_final_result *result, char *text, size_t capacity);
void pc_trace_result(const char *name, uint32_t index, const struct rk_final_result *result);
void pc_trace_discard(uint32_t cookie, const char *reason);

#endif
