/*
 * PC-MCU本地命令分发层。
 *
 * 输入是状态机已经收齐的完整帧。按 CommandID 选择需要读取的字段，
 * 无参命令跳过整个包体，随后由处理函数执行并生成完整 PC 响应 PDU。
 * 它不调用socket；RK执行由独立测试业务层编排，新增命令添加处理函数和表项。
 */
#ifndef PC_DISPATCH_H
#define PC_DISPATCH_H

#include "pc_protocol.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 容纳双颗DDR结果、最长转义FRU标签和18项共用统计；含18字节头，PDU上限仍为4096。 */
#define PC_DISPATCH_RESPONSE_CAPACITY 1024U

typedef enum {
    PC_DISPATCH_ERROR = -1,          /* 接口参数或内部组包失败，应关闭连接。 */
    PC_DISPATCH_NO_RESPONSE = 0,     /* 合法帧，但当前没有本地同步响应。 */
    PC_DISPATCH_RESPONSE_READY = 1,  /* response中已有可直接发送的完整PDU。 */
} pc_dispatch_result_t;

typedef struct {
    uint8_t data[PC_DISPATCH_RESPONSE_CAPACITY]; /* 18字节头+JSON正文。 */
    uint32_t length;                           /* data中的有效字节数。 */
    uint16_t command_id, request_command;      /* 发送诊断：本帧命令；仅0006使用原请求号。 */
    uint32_t result_index;                     /* 仅0105/0109使用，不额外写入线上帧。 */
} pc_dispatch_response_t;

/**
 * @brief 从完整帧读取本命令所需字段并执行一条PC本地业务。
 * @param[in] request 非NULL完整帧，头部须先由PC状态机校验；正文借用至返回。
 * @param[in] mcu_tx_sequence 本连接MCU待发送序号，本函数不推进计数。
 * @param[out] response 非NULL响应缓冲；两个指针有效后先将length清0。
 * @return RESPONSE_READY表示完整响应PDU可发送；NO_RESPONSE表示当前无同步
 *         响应；ERROR表示接口参数或内部错误，TCP调用方应关闭连接。
 * @note 未知命令按命令号返回0x0006/notSupported。必需数据无法定位或格式错误时
 *       回invalidArgument，未消费的字段值不参与业务校验。
 *       解析树在返回前释放，原始帧仍归调用方。仅成功发送完整PDU
 *       后由TCP任务推进Seq；不调用socket或透传RK帧。任务上下文执行，部分命令
 *       会同步访问Flash/I2C或等待事务锁，返回响应就绪不代表PC已收到。
 */
pc_dispatch_result_t pc_dispatch_handle(
    const pc_protocol_frame_t *request,
    uint32_t mcu_tx_sequence,
    pc_dispatch_response_t *response);

/** TCP有界等待后调用；无连接也推进电源编排和业务超时，不读写socket或推进Seq。 */
void pc_dispatch_poll(void);
#if defined(B1_RK_UART)
/* TCP任务处理调试set。Freq/freq接受-1或非负MHz，其他时序接受uint32。NULL表示受理。 */
const char *pc_dispatch_debug_set(const char *name, int64_t value);
#endif
/* 由唯一TCP任务周期调用，领取异步完整PDU；1就绪、0无、-1失败须关闭连接。
 * 使用传入的MCU发送序号，不回显PC/RK序号。成功发送后TCP任务才递增计数。
 */
int pc_dispatch_next_response(uint32_t sequence, pc_dispatch_response_t *response);
/* 仅当整个PDU都成功提交给本连接的TCP发送缓冲时调用。 */
void pc_dispatch_response_sent(uint16_t command);
/* 已观察到对端 TCP 对当前 0105/0109 末字节的累计确认。无需 PC 应用层应答。 */
void pc_dispatch_result_acked(void);
/* 供 8888 发送任务查询，1 表示仍有结果待交付，0 包括已显式取消。 */
int pc_dispatch_result_pending(void);
/* 显式停止、结束整轮或关站成功受理时清除尚未交付的旧结果。 */
void pc_dispatch_discard_result(void);
/** 当前连接结束时保留可续接的 FUNC/PARA 和未确认结果，其他应答仍随原连接回收。 */
void pc_dispatch_disconnected(void);

#ifdef __cplusplus
}
#endif

#endif /* PC_DISPATCH_H */
