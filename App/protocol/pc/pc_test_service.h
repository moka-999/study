/* 适配已校验的PC请求，将测试事件编码为协议响应。 */
#ifndef PC_TEST_SERVICE_H
#define PC_TEST_SERVICE_H

#include "pc_response.h"
#include "pc_test_message.h"

pc_dispatch_result_t pc_test_service_start(uint16_t request_command, const pc_test_start_view_t *start,
    uint32_t sequence, pc_dispatch_response_t *response);
pc_dispatch_result_t pc_test_shmoo_start(const cJSON *root, uint32_t sequence,
    pc_dispatch_response_t *response);
pc_dispatch_result_t pc_test_round_begin(uint32_t sequence, pc_dispatch_response_t *response);
pc_dispatch_result_t pc_test_round_end(uint32_t failed_mask,
    uint32_t sequence, pc_dispatch_response_t *response);
pc_dispatch_result_t pc_test_slt_start(const pc_test_start_view_t *start,
    uint32_t sequence, pc_dispatch_response_t *response);
int pc_test_service_poll(uint32_t sequence, pc_dispatch_response_t *response);
/** 读取最近一次已受理FUNC/PARA/SLT的已识别时序字段，只供TCP任务本地诊断。
 * 返回只读借用指针：NULL=尚未保存或该请求未提供/null；{}与空字符串原样保留。
 * 不包含硬件生效状态，不写W25、不生成新响应字段、不合并上一请求的参数。
 * 下一次成功受理开始请求会替换并释放旧对象；拒绝、结果结束或断线不覆盖副本。
 * 调用者不得修改/释放或跨下一次受理保留该指针，也不得从其他任务无锁读取。
 */
const cJSON *pc_test_service_timing_parameters(void);

#endif
