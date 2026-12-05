#ifndef RK_FRAME_INTERNAL_H
#define RK_FRAME_INTERNAL_H

#include "frame.h"

enum {
    RK_WIRE_HEADER_SIZE = 5, /* Sync、Length、HCRC */
    RK_WIRE_SEQ_SIZE = 8,
    RK_WIRE_TRAILER_SIZE = 3, /* FCRC、Footer */
    TLV_PAYLOAD_OFFSET = RK_WIRE_HEADER_SIZE + RK_WIRE_SEQ_SIZE,
};

_Static_assert(TLV_PAYLOAD_OFFSET + RK_WIRE_TRAILER_SIZE == TLV_FRAME_MIN, "RK frame layout");

/* 仅供已验证帧头、帧尾和两段 CRC 的解包器/流状态机使用。
 * body 从 8 字节 Seq 开始，长度取自实际收包边界；仍独立校验所有 TLV。 */
int rk_frame_decode_body(const uint8_t *body, uint16_t body_len, tlv_frame_t *out);

#endif
