/* 按命令读取 8888 请求，只为命令实际使用的成员创建 cJSON 节点。 */
#ifndef PC_REQUEST_FIELDS_H
#define PC_REQUEST_FIELDS_H

#include "pc_protocol.h"

typedef enum {
    PC_FIELD_VALUE,   /* 字符串、数字、布尔或 null。 */
    PC_FIELD_OBJECT,  /* children 指向该对象的字段表。 */
    PC_FIELD_LIST,    /* children 指向一份元素描述，元素描述的 key 留空。 */
    PC_FIELD_PRESENT  /* 只记录成员存在，值用 null 占位。 */
} pc_field_kind_t;

typedef struct pc_field_schema {
    const char *key;
    pc_field_kind_t kind;
    const struct pc_field_schema *children;
} pc_field_schema_t;

/* schema 为静态表，以空 key 结束。成功时调用方释放 *out，失败时 *out 为 NULL。 */
pc_json_result_t pc_request_read_fields(const uint8_t *json, size_t len,
                                       const pc_field_schema_t *schema, cJSON **out);

#endif
