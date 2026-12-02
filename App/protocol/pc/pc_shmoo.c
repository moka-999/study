#include "pc_shmoo.h"
#include "board_rk_config.h"
#include <string.h>

static const char *const s_axes[PC_SHMOO_MAX_AXES] = {"x", "y", "z"};
static const char *const s_rails[DDR_RAIL_COUNT] = {"vdd1", "vdd2", "vddq"};
/* 索引0单独表示默认启动；索引1至8是RK可选择的频率，单位MHz。 */
static const int16_t s_frequencies[] = {-1, 266, 533, 800, 1066, 1333, 1600, 1866, 2133};

enum { SHMOO_FIELD_FREQ = DDR_RAIL_COUNT + PC_TIMING_PARAMETER_COUNT };

/* 仅对协议示例中的电压首字母兼容大写；时序字段沿用0103的大小写和映射。 */
static int axis_field(const char *name)
{
    if (!name) return -1;
    if (name[0] == 'v' || name[0] == 'V') {
        for (int rail = 0; rail < DDR_RAIL_COUNT; ++rail) {
            if (strcmp(name + 1, s_rails[rail] + 1) == 0) return rail;
        }
    }
    int timing = pc_timing_field_index(name);
    return timing < 0 ? -1 : DDR_RAIL_COUNT + timing;
}

/* cJSON以double存储JSON数值；限制在可连续精确表示整数的范围内，接受700.0。 */
static int read_axis_value(const cJSON *object, const char *key, int64_t *value)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, key);
    if (!cJSON_IsNumber(item)) return 0;
    const double number = item->valuedouble;
    if (!(number >= -1.0 && number <= 9007199254740991.0)) return 0;
    *value = (int64_t)number;
    return (double)*value == number;
}

static int rail_range_valid(const pc_shmoo_axis_t *axis)
{
    const int vdd1 = axis->field == DDR_RAIL_VDD1;
    const unsigned min_mv = vdd1 ? DDR_VDD1_WRITABLE_MIN_MV : DDR_VDDX_WRITABLE_MIN_MV;
    const unsigned max_mv = vdd1 ? DDR_VDD1_WRITABLE_MAX_MV : DDR_VDDX_WRITABLE_MAX_MV;
    const unsigned quantum = vdd1 ? DDR_VDD1_STEP_MV : DDR_VDDX_STEP_MV;
    if (axis->min < min_mv || axis->max > max_mv || (axis->min - min_mv) % quantum) return 0;
    /* max是上限。只有生成第二个坐标时，step才会施加到TPS。 */
    return axis->step > axis->max - axis->min || axis->step % quantum == 0U;
}

/* Y轴只用上下限。把命中的连续表项转换为步长1的索引区间，复用逐点遍历。 */
static const char *select_frequencies(int64_t low, int64_t high, pc_shmoo_axis_t *axis)
{
    unsigned first = 0U, last = 0U;
    if (low == -1) {
        if (high != -1) return "invalidArgument";
    } else {
        for (unsigned i = 1U; i < sizeof(s_frequencies) / sizeof(s_frequencies[0]); ++i) {
            if (s_frequencies[i] < low || s_frequencies[i] > high) continue;
            if (!first) first = i;
            last = i;
        }
        if (!first) return "invalidArgument";
        if (!B1_RK_FREQ_ENABLE) return "notSupported";
    }
    *axis = (pc_shmoo_axis_t){.field = SHMOO_FIELD_FREQ, .min = first, .max = last,
                              .step = 1U, .current = first};
    return NULL;
}

static const char *parse_axis(const cJSON *object, unsigned index, pc_shmoo_axis_t *axis)
{
    if (!cJSON_IsObject(object)) return "invalidArgument";
    int field = axis_field(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(object, "type")));
    int64_t low, high, step;
    if (field < 0 || !read_axis_value(object, "min", &low) ||
        !read_axis_value(object, "max", &high) || low > high) return "invalidArgument";
    if (index == 1U) {
        if (field != SHMOO_FIELD_FREQ) return "invalidArgument";
        return select_frequencies(low, high, axis);
    }
    if (low < 0 || !read_axis_value(object, "step", &step) || step <= 0) return "invalidArgument";
    *axis = (pc_shmoo_axis_t){.field = (uint8_t)field, .min = (uint64_t)low, .max = (uint64_t)high,
                              .step = (uint64_t)step, .current = (uint64_t)low};
    if (index == 0U)
        return field < DDR_RAIL_COUNT && rail_range_valid(axis) ? NULL : "invalidArgument";
    if (field < DDR_RAIL_COUNT || field == SHMOO_FIELD_FREQ || high > UINT32_MAX)
        return "invalidArgument";
    return B1_RK_TIMING_ENABLE ? NULL : "notSupported";
}

const char *pc_shmoo_parse(const cJSON *root, pc_shmoo_plan_t *plan)
{
    if (!plan || !cJSON_IsObject(root)) return "invalidArgument";
    const cJSON *memory = cJSON_GetObjectItemCaseSensitive(root, "memoryType");
    const char *type = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "algorithmType"));
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "algorithmName"));
    if (!type || !name) return "invalidArgument";
    const rk_command_descriptor_t *algorithm = rk_command_find_by_name(name);
    if (strcmp(type, "functional") != 0 || !algorithm ||
        algorithm->category != RK_COMMAND_CATEGORY_FUNCTIONAL) return "notSupported";

    const cJSON *axes = cJSON_GetObjectItemCaseSensitive(root, "shmoo");
    if (!cJSON_IsObject(axes)) return "invalidArgument";
    pc_shmoo_plan_t parsed = {.algorithm = algorithm, .memory_type = DDR_MEMORY_LPDDR4X};
    if (memory) {
        const char *memory_name = cJSON_GetStringValue(memory);
        if (!memory_name) return "invalidArgument";
        if (strcmp(memory_name, "LPDDR4") == 0) parsed.memory_type = DDR_MEMORY_LPDDR4;
        else if (strcmp(memory_name, "LPDDR4X") != 0) return "invalidArgument";
    }
    parsed.axis_count = cJSON_GetObjectItemCaseSensitive(axes, "z") ? PC_SHMOO_MAX_AXES : PC_SHMOO_MIN_AXES;
    for (unsigned i = 0U; i < parsed.axis_count; ++i) {
        const char *error = parse_axis(cJSON_GetObjectItemCaseSensitive(axes, s_axes[i]), i, &parsed.axes[i]);
        if (error) return error;
    }
    *plan = parsed;
    return NULL;
}

int64_t pc_shmoo_axis_value(const pc_shmoo_axis_t *axis)
{
    return axis->field == SHMOO_FIELD_FREQ ? s_frequencies[axis->current] : (int64_t)axis->current;
}

void pc_shmoo_apply(const pc_shmoo_plan_t *plan, pc_power_target_t *target,
                    pc_timing_parameters_t *timing)
{
    for (unsigned i = 0U; i < plan->axis_count; ++i) {
        const pc_shmoo_axis_t *axis = &plan->axes[i];
        if (axis->field < DDR_RAIL_COUNT) {
            target->mv[axis->field] = (uint16_t)axis->current;
        } else if (axis->field == SHMOO_FIELD_FREQ) {
            timing->frequency = pc_shmoo_axis_value(axis);
        } else {
            unsigned index = axis->field - DDR_RAIL_COUNT;
            timing->present |= (uint16_t)(1U << index);
            timing->values[index] = (uint32_t)axis->current;
        }
    }
}

/* 找第一根还能再走一步的轴。用剩余跨度比较，既不计算总点数，也不需要乘法。 */
static unsigned next_axis(const pc_shmoo_plan_t *plan)
{
    for (unsigned i = 0U; i < plan->axis_count; ++i) {
        const pc_shmoo_axis_t *axis = &plan->axes[i];
        if (axis->step <= axis->max - axis->current) return i;
    }
    return plan->axis_count;
}

int pc_shmoo_is_last(const pc_shmoo_plan_t *plan)
{
    return next_axis(plan) == plan->axis_count;
}

void pc_shmoo_advance(pc_shmoo_plan_t *plan)
{
    unsigned next = next_axis(plan);
    if (next == plan->axis_count) return;
    plan->axes[next].current += plan->axes[next].step;
    for (unsigned i = 0U; i < next; ++i) plan->axes[i].current = plan->axes[i].min;
}

cJSON *pc_shmoo_result_create(const pc_shmoo_plan_t *plan, uint8_t failed_mask)
{
    cJSON *body = cJSON_CreateObject();
    if (!body || !cJSON_AddStringToObject(body, "algorithmType", "functional") ||
        !cJSON_AddStringToObject(body, "algorithmName", plan->algorithm->name) ||
        !cJSON_AddStringToObject(body, "shmooprogress", pc_shmoo_is_last(plan) ? "completed" : "running"))
        goto fail;
    cJSON *results = cJSON_AddArrayToObject(body, "testResults");
    if (!results) goto fail;
    for (unsigned die = 0U; die < PC_FUNCTIONAL_DIE_COUNT; ++die) {
        cJSON *entry = cJSON_CreateObject();
        if (!cJSON_AddItemToArray(results, entry)) {
            cJSON_Delete(entry);
            goto fail;
        }
        if (!cJSON_AddNumberToObject(entry, "mirrorIndex", die)) goto fail;
        cJSON *point = cJSON_AddObjectToObject(entry, "shmoopoint");
        if (!point) goto fail;
        for (unsigned i = 0U; i < plan->axis_count; ++i) {
            /* 实际坐标介于默认频率 -1 和普通时序 UINT32_MAX，均可精确写成 JSON 数字。 */
            if (!cJSON_AddNumberToObject(point, s_axes[i], (double)pc_shmoo_axis_value(&plan->axes[i])))
                goto fail;
        }
        if (!cJSON_AddNumberToObject(entry, "testStatus", (failed_mask & (1U << die)) ? 0 : 1))
            goto fail;
    }
    return body;
fail:
    cJSON_Delete(body);
    return NULL;
}
