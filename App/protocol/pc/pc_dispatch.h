/*
 * PC-MCU本地命令分发层。
 *
 * 输入是状态机已经收齐的完整帧。按 CommandID 选择需要读取的字段，
 * 无参命令跳过整个包体，随后由处理函数执行并生成完整 PC 响应 PDU。
 * 它不调用socket；RK执行由独立测试业务层编排，新增命令添加处理函数和表项。
 */
#ifndef PC_DISPATCH_H
#define PC_DISPATCH_H

#include "pc_response.h"

#ifdef __cplusplus
extern "C" {
#endif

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

#ifdef __cplusplus
}
#endif

#endif /* PC_DISPATCH_H */
