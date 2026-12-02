/* B1 的 8888 请求按命令号选择实际消费的字段。 */
#ifndef PC_REQUEST_SCHEMA_H
#define PC_REQUEST_SCHEMA_H

#include "pc_request_fields.h"

/* 拒绝 FUNC/PARA 时只提取唯一的 algorithmIndex，用于关联 PC 的计划项。 */
extern const pc_field_schema_t pc_index_only[];

/* 无参数或未实现的命令返回 OK 并置 *out=NULL，不读取正文。
 * 有参命令成功后由调用方释放 *out；缺字段及实际取值由各业务入口校验。 */
pc_json_result_t pc_request_parse_by_command(uint16_t command, const uint8_t *json,
                                            size_t length, cJSON **out);

#endif
