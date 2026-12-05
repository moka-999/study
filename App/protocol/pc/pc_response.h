#ifndef PC_RESPONSE_H
#define PC_RESPONSE_H
#include "pc_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 容纳双颗DDR结果、最长转义FRU标签和18项共用统计；含18字节头，PDU上限仍为4096。 */
#define PC_DISPATCH_RESPONSE_CAPACITY 1024U

typedef enum {
    PC_DISPATCH_ERROR = -1,         /* 接口参数或内部组包失败，应关闭连接。 */
    PC_DISPATCH_NO_RESPONSE = 0,    /* 合法帧，但当前没有本地同步响应。 */
    PC_DISPATCH_RESPONSE_READY = 1, /* response中已有可直接发送的完整PDU。 */
} pc_dispatch_result_t;

typedef struct pc_dispatch_response {
    uint8_t data[PC_DISPATCH_RESPONSE_CAPACITY]; /* 18字节头+JSON正文。 */
    uint32_t length;                             /* data中的有效字节数。 */
    uint16_t command_id, request_command;        /* 发送诊断：本帧命令；仅0006使用原请求号。 */
    uint32_t result_index;                       /* 仅0105/0109使用，不额外写入线上帧。 */
} pc_dispatch_response_t;

/* Copy a serialized body into an outgoing PDU and record its command for the sender. */
pc_dispatch_result_t pc_response_pack(uint16_t command, uint32_t sequence, const uint8_t *body, uint32_t size,
                                      pc_dispatch_response_t *response);

#ifdef __cplusplus
}
#endif
#endif
