#include "b1_tcp_progress.h"
#include "lwip/api.h"
#include "lwip/sockets.h"
#include "lwip/tcp.h"
#include <string.h>

/* 仅在 lwIP 的 getsockopt 核心锁内读取 PCB；非本选项返回 0，由 lwIP 继续处理。 */
int b1_tcp_progress_option(const struct netconn *conn, int level, int option,
                           void *value, uint32_t *length, int *error)
{
    if (level != IPPROTO_TCP || option != B1_TCP_TX_PROGRESS) return 0;
    if (!conn || NETCONNTYPE_GROUP(conn->type) != NETCONN_TCP ||
        !conn->pcb.tcp || conn->pcb.tcp->state == LISTEN) {
        *error = ENOTCONN;
    } else if (!value || !length || *length < sizeof(b1_tcp_progress_t)) {
        *error = EINVAL;
    } else {
        b1_tcp_progress_t progress = {conn->pcb.tcp->snd_lbb, conn->pcb.tcp->lastack};
        memcpy(value, &progress, sizeof(progress));
        *length = sizeof(progress);
        *error = 0;
    }
    return 1;
}
