#ifndef PC_SESSION_H
#define PC_SESSION_H
#include "pc_dispatch.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Accepted stop, round end or site close supersedes all outstanding power replies. */
void pc_session_cancel_power_replies(void);
/** TCP有界等待后调用；无连接也推进电源编排和业务超时，不读写socket或推进Seq。 */
void pc_dispatch_poll(void);
/* 由唯一TCP任务周期调用，领取异步完整PDU；1就绪、0无、-1失败须关闭连接。
 * 使用传入的MCU发送序号，不回显PC/RK序号。成功发送后TCP任务才递增计数。
 */
int pc_dispatch_next_response(uint32_t sequence, pc_dispatch_response_t *response);
/* 仅当整个PDU都成功提交给本连接的TCP发送缓冲时调用。 */
void pc_dispatch_response_sent(uint16_t command);
/** 当前连接结束时保留可续接的 FUNC/PARA 和未确认结果，其他应答仍随原连接回收。 */
void pc_dispatch_disconnected(void);

#ifdef __cplusplus
}
#endif
#endif
