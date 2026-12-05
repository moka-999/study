/* 010E扫描计划及010F逐点上报；只保存三根轴，无逐点结果缓存。 */
#ifndef PC_SHMOO_H
#define PC_SHMOO_H

#include "business_error.h"
#include "test_shmoo_plan.h"
#include "pc_test_message.h"

/* 解析010E完整正文，检查当前固件支持的轴、TPS范围和原生步进；
 * 成功返回BUSINESS_OK并定位第一个点，失败返回业务错误且plan保持原值。 */
business_error_t pc_shmoo_parse(const cJSON *root, pc_shmoo_plan_t *plan);

/* 创建当前点的010F正文，failed_mask的位0/1标记对应镜像失败。
 * 每颗都带坐标；最后一点写completed，调用方持有并释放成功返回的对象。 */
cJSON *pc_shmoo_result_create(const pc_shmoo_plan_t *plan, uint8_t failed_mask);

#endif
