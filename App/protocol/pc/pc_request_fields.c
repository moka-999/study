#include "pc_request_fields.h"
#include "cJSON.h"
#include <string.h>

typedef struct {
    const uint8_t *at, *end;
} cursor_t;

static int blank(uint8_t c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static void skip_space(cursor_t *r)
{
    while (r->at < r->end && blank(*r->at)) ++r->at;
}

static int take(cursor_t *r, uint8_t c)
{
    if (r->at == r->end || *r->at != c) return 0;
    ++r->at;
    return 1;
}

static int hex4(const uint8_t *p)
{
    int value = 0;
    for (unsigned i = 0; i < 4; ++i) {
        int c = p[i], digit;
        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
        else return -1;
        value = value * 16 + digit;
    }
    return value;
}

/* 未使用的字符串只找闭引号。实际读取的字符串值还要保证能无损转成 C 字符串。 */
static int read_string(cursor_t *r, int validate)
{
    const uint8_t *start = r->at;
    if (!take(r, '"')) return 0;
    while (r->at < r->end) {
        uint8_t c = *r->at++;
        if (c == '"') return !validate || pc_json_utf8_is_valid(start, (size_t)(r->at - start), NULL);
        if (validate && c < 0x20) return 0;
        if (c != '\\') continue;
        if (r->at == r->end) return 0;
        c = *r->at++;
        if (!validate) continue;
        if (c != 'u') {
            if (!c || !strchr("\"\\/bfnrt", c)) return 0;
            continue;
        }
        if (r->end - r->at < 4) return 0;
        int code = hex4(r->at);
        r->at += 4;
        if (code <= 0 || (code >= 0xDC00 && code <= 0xDFFF)) return 0;
        if (code >= 0xD800 && code <= 0xDBFF) {
            if (r->end - r->at < 6 || r->at[0] != '\\' || r->at[1] != 'u') return 0;
            int low = hex4(r->at + 2);
            if (low < 0xDC00 || low > 0xDFFF) return 0;
            r->at += 6;
        }
    }
    return 0;
}

/* 协议字段名均为 ASCII 标识符；允许 PC 把字符写成 \uXXXX，不为键名申请堆空间。 */
static int key_matches(const uint8_t *p, const uint8_t *end, const char *name)
{
    while (p < end && *name) {
        int code = *p++;
        if (code == '\\') {
            if (end - p < 5 || *p++ != 'u') return 0;
            code = hex4(p);
            p += 4;
        }
        if (code != (unsigned char)*name++) return 0;
    }
    return p == end && !*name;
}

static int atom_end(uint8_t c)
{
    return blank(c) || c == ',' || c == ']' || c == '}' ||
           c == ':' || c == '"' || c == '[' || c == '{';
}

/* 未使用的值一直跳到本层分隔符。只辨别引号和嵌套边界，允许裸文本、空白和空槽。 */
static int skip_value(cursor_t *r, unsigned depth, int require_content)
{
    const uint8_t *start = r->at;
    uint8_t closes[CJSON_NESTING_LIMIT];
    unsigned count = 0;
    while (r->at < r->end) {
        uint8_t c = *r->at;
        if (!count && (c == ',' || c == ']' || c == '}')) break;
        if (c == '"') {
            if (!read_string(r, 0)) return 0;
            continue;
        }
        ++r->at;
        if (c == '[' || c == '{') {
            if (depth + count >= CJSON_NESTING_LIMIT) return 0;
            closes[count++] = c == '[' ? ']' : '}';
        } else if (c == ']' || c == '}') {
            if (closes[count - 1U] != c) return 0;
            --count;
        }
    }
    return count == 0 && (!require_content || r->at > start);
}

static int digit(uint8_t c)
{
    return c >= '0' && c <= '9';
}

/* cJSON 的数字转换依赖 strtod，先排除 01、1. 等不符合 JSON 的拼写。 */
static int number_valid(const uint8_t *p, const uint8_t *end)
{
    if (p < end && *p == '-') ++p;
    if (p == end || !digit(*p)) return 0;
    if (*p++ != '0') {
        while (p < end && digit(*p)) ++p;
    }
    if (p < end && *p == '.') {
        ++p;
        if (p == end || !digit(*p)) return 0;
        do { ++p; } while (p < end && digit(*p));
    }
    if (p < end && (*p == 'e' || *p == 'E')) {
        ++p;
        if (p < end && (*p == '+' || *p == '-')) ++p;
        if (p == end || !digit(*p)) return 0;
        do { ++p; } while (p < end && digit(*p));
    }
    return p == end;
}

static pc_json_result_t read_field(cursor_t *r, const pc_field_schema_t *field,
                                   unsigned depth, cJSON **out);

static pc_json_result_t read_container(cursor_t *r, const pc_field_schema_t *fields,
                                      int object, unsigned depth, cJSON **out)
{
    if (depth >= CJSON_NESTING_LIMIT) return PC_JSON_ERROR_SYNTAX;
    uint8_t closing = object ? '}' : ']';
    ++r->at;
    *out = object ? cJSON_CreateObject() : cJSON_CreateArray();
    if (!*out) return PC_JSON_ERROR_SYNTAX;
    skip_space(r);
    if (take(r, closing)) return PC_JSON_OK;
    for (;;) {
        const pc_field_schema_t *field = fields;
        if (object) {
            const uint8_t *start = r->at;
            if (!read_string(r, 0)) return PC_JSON_ERROR_SYNTAX;
            while (field->key && !key_matches(start + 1, r->at - 1, field->key)) ++field;
            if (!field->key) field = NULL;
            skip_space(r);
            if (!take(r, ':')) return PC_JSON_ERROR_SYNTAX;
            skip_space(r);
        }
        if (field) {
            if (object && cJSON_GetObjectItemCaseSensitive(*out, field->key))
                return PC_JSON_ERROR_DUPLICATE_KEY;
            cJSON *item = NULL;
            pc_json_result_t result = read_field(r, field, depth + 1U, &item);
            if (result != PC_JSON_OK || !(object ? cJSON_AddItemToObjectCS(*out, field->key, item)
                                                 : cJSON_AddItemToArray(*out, item))) {
                cJSON_Delete(item);
                return result != PC_JSON_OK ? result : PC_JSON_ERROR_SYNTAX;
            }
        } else if (!skip_value(r, depth + 1U, 0)) {
            return PC_JSON_ERROR_SYNTAX;
        }
        skip_space(r);
        if (take(r, closing)) return PC_JSON_OK;
        if (!take(r, ',')) return PC_JSON_ERROR_SYNTAX;
        skip_space(r);
        /* 容许末尾逗号；连续两个逗号没有对应的成员或元素，下一次读取会失败。 */
        if (take(r, closing)) return PC_JSON_OK;
    }
}

static pc_json_result_t read_field(cursor_t *r, const pc_field_schema_t *field,
                                   unsigned depth, cJSON **out)
{
    if (r->at == r->end) return PC_JSON_ERROR_SYNTAX;
    if (field->kind == PC_FIELD_PRESENT) {
        if (!skip_value(r, depth, 1)) return PC_JSON_ERROR_SYNTAX;
        *out = cJSON_CreateNull();
        return *out ? PC_JSON_OK : PC_JSON_ERROR_SYNTAX;
    }
    const uint8_t *start = r->at;
    if (*start == '{' && field->kind == PC_FIELD_OBJECT)
        return read_container(r, field->children, 1, depth, out);
    if (*start == '[' && field->kind == PC_FIELD_LIST)
        return read_container(r, field->children, 0, depth, out);
    if (*start == '"') {
        if (!read_string(r, 1)) return PC_JSON_ERROR_SYNTAX;
    } else {
        while (r->at < r->end && !atom_end(*r->at)) ++r->at;
        if (start == r->at) return PC_JSON_ERROR_SYNTAX;
        if (*start == '-' || digit(*start)) {
            if (!number_valid(start, r->at)) return PC_JSON_ERROR_SYNTAX;
        } else if (!((r->at - start == 4 && !memcmp(start, "true", 4)) ||
                     (r->at - start == 5 && !memcmp(start, "false", 5)) ||
                     (r->at - start == 4 && !memcmp(start, "null", 4)))) {
            return PC_JSON_ERROR_SYNTAX;
        }
    }
    const char *end = NULL;
    *out = cJSON_ParseWithLengthOpts((const char *)start, (size_t)(r->at - start), &end, 0);
    return *out && end == (const char *)r->at ? PC_JSON_OK : PC_JSON_ERROR_SYNTAX;
}

pc_json_result_t pc_request_read_fields(const uint8_t *json, size_t len,
                                       const pc_field_schema_t *schema, cJSON **out)
{
    if (!out) return PC_JSON_ERROR_ARGUMENT;
    *out = NULL;
    if (!json || !len || len > PC_PROTOCOL_MAX_JSON_SIZE || !schema) return PC_JSON_ERROR_ARGUMENT;
    cursor_t r = {json, json + len};
    skip_space(&r);
    if (r.at == r.end || *r.at != '{') return PC_JSON_ERROR_ROOT_TYPE;
    pc_json_result_t result = read_container(&r, schema, 1, 0, out);
    skip_space(&r);
    if (result == PC_JSON_OK && r.at != r.end) result = PC_JSON_ERROR_TRAILING_DATA;
    if (result != PC_JSON_OK) {
        cJSON_Delete(*out);
        *out = NULL;
    }
    return result;
}
