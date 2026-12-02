#ifndef B1_TCP_PROGRESS_H
#define B1_TCP_PROGRESS_H

#include <stdint.h>

/* 本机 getsockopt 选项，仅供 8888 查询 TCP 字节序号，不占用线上协议编号。 */
#define B1_TCP_TX_PROGRESS 0x4251
typedef struct {
    uint32_t next_sequence;  /* 已送入发送缓冲的数据末端，指向下一字节。 */
    uint32_t acknowledged;   /* 对端累计 ACK，指向对端期望的下一字节。 */
} b1_tcp_progress_t;

struct netconn;
int b1_tcp_progress_option(const struct netconn *conn, int level, int option,
                           void *value, uint32_t *length, int *error);
#define LWIP_HOOK_SOCKETS_GETSOCKOPT(fd, sock, level, opt, val, len, err) \
    b1_tcp_progress_option((sock)->conn, level, opt, val, len, err)

#endif
