#include "serial_net.h"

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t value)
{
    unsigned int i;
    for (i = 0; i < 4U; ++i) p[i] = (uint8_t)(value >> (8U * i));
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, uint16_t length)
{
    for (uint16_t i = 0; i < length; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8U; ++bit) crc = (crc >> 1) ^ ((crc & 1U) ? 0xedb88320U : 0U);
    }
    return crc;
}

uint32_t sn_crc32(const uint8_t *data, uint16_t length)
{
    return ~crc32_update(0xffffffffU, data, length);
}

typedef struct {
    uint8_t *wire;
    uint16_t mark, out;
} cobs_writer_t;

static void cobs_write(cobs_writer_t *w, const uint8_t *data, uint16_t length)
{
    for (uint16_t i = 0; i < length; ++i) {
        if (data[i]) {
            w->wire[w->out++] = data[i];
            if (w->out - w->mark < 255) continue;
        }
        w->wire[w->mark] = (uint8_t)(w->out - w->mark);
        w->mark = w->out++;
    }
}

uint16_t sn_pack(const sn_frame_t *f, uint8_t *wire, uint16_t capacity)
{
    if (!f || !wire || !f->session || f->length > SN_ETH_MAX || capacity < SN_WIRE_MAX)
        return 0;
    uint8_t header[14] = {SN_VERSION, f->op, f->status, 0};
    uint8_t checksum[4];
    put32(header + 4, f->session);
    put32(header + 8, f->sequence);
    header[12] = (uint8_t)f->length;
    header[13] = (uint8_t)(f->length >> 8);
    uint32_t crc = crc32_update(0xffffffffU, header, sizeof(header));
    put32(checksum, ~crc32_update(crc, f->data, f->length));

    cobs_writer_t writer = {wire, 0U, 1U};
    cobs_write(&writer, header, sizeof(header));
    cobs_write(&writer, f->data, f->length);
    cobs_write(&writer, checksum, sizeof(checksum));
    wire[writer.mark] = (uint8_t)(writer.out - writer.mark);
    wire[writer.out++] = 0U;
    return writer.out;
}

void sn_parser_reset(sn_parser_t *p)
{
    p->used = 0; p->overflow = 0;
}

int sn_feed(sn_parser_t *p, uint8_t byte, sn_frame_t *f)
{
    /* Removing COBS codes always leaves the decoded prefix behind the reader. */
    uint8_t *raw = p->encoded;
    uint16_t i = 0, n = 0, used;
    if (byte != 0U) {
        if (p->used < sizeof(p->encoded)) p->encoded[p->used++] = byte;
        else p->overflow = 1;
        return 0;
    }
    used = p->used; p->used = 0;
    if (p->overflow) { p->overflow = 0; return -1; }
    if (!used) return 0;
    while (i < used) {
        uint8_t code = p->encoded[i++], j;
        if (!code || (unsigned int)i + code - 1U > used) return -1;
        for (j = 1; j < code; ++j) {
            if (n >= SN_RAW_MAX) return -1;
            raw[n++] = p->encoded[i++];
        }
        if (code != 0xffU && i < used) {
            if (n >= SN_RAW_MAX) return -1;
            raw[n++] = 0;
        }
    }
    if (n < 18U || raw[0] != SN_VERSION || raw[3] != 0U || !get32(raw + 4)) return -1;
    used = (uint16_t)((uint16_t)raw[12] | (uint16_t)raw[13] << 8);
    if (used > SN_ETH_MAX || n != used + 18U || sn_crc32(raw, n - 4U) != get32(raw + n - 4U))
        return -1;
    f->op = raw[1]; f->status = raw[2]; f->session = get32(raw + 4);
    f->sequence = get32(raw + 8); f->length = used;
    for (i = 0; i < used; ++i) f->data[i] = raw[14U + i];
    return 1;
}

static int same_request(const sn_frame_t *a, const sn_frame_t *b)
{
    unsigned int i;
    if (a->op != b->op || a->status != b->status || a->length != b->length) return 0;
    for (i = 0; i < a->length; ++i) if (a->data[i] != b->data[i]) return 0;
    return 1;
}

/* Only length bytes are part of a transaction, including in the replay cache. */
static void copy_frame(sn_frame_t *to, const sn_frame_t *from)
{
    to->op = from->op;
    to->status = from->status;
    to->session = from->session;
    to->sequence = from->sequence;
    to->length = from->length;
    for (uint16_t i = 0; i < from->length; ++i) to->data[i] = from->data[i];
}

int sn_server_handle(sn_server_t *s, const sn_frame_t *q, sn_frame_t *r,
                     sn_execute_t execute, void *context)
{
    r->op = q->op | SN_REPLY; r->session = q->session; r->sequence = q->sequence;
    r->status = SN_INVALID; r->length = 0;
    if (!q->session || q->status || q->length > SN_ETH_MAX ||
        q->op < SN_HELLO || q->op > SN_RELEASE) return -1;
    if (s->valid && s->request.session == q->session) {
        if (s->request.sequence == q->sequence) {
            if (!same_request(&s->request, q)) return -1;
            copy_frame(r, &s->response);
            return 0;
        }
        if (q->sequence != s->request.sequence + 1U) {
            /* 旧SEND可能根本未到达，显式归还不能为补序号而重发未知数据。
             * 仅同session、空RELEASE允许前向跳号；半圈之外及旧序号仍拒绝。
             */
            uint32_t forward = q->sequence - s->request.sequence;
            const uint32_t forward_limit = 0x7fffffffU;
            if (q->op != SN_RELEASE || q->length != 0U ||
                forward == 0U || forward > forward_limit) return -1;
        }
    } else if (s->valid || q->op != SN_HELLO || q->length != 0U) {
        return -1;
    }
    execute(context, q, r);
    if (r->length > SN_ETH_MAX) { r->length = 0; r->status = SN_IO_ERROR; }
    copy_frame(&s->request, q);
    copy_frame(&s->response, r);
    s->valid = 1;
    return 1;
}
