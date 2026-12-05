#include "pc_request_schema.h"
#include "pc_test_message.h"
#include "rk_timing_fields.h"
#include <string.h>

#define VALUE(key) {key, PC_FIELD_VALUE, NULL}
#define OBJECT(key, fields) {key, PC_FIELD_OBJECT, fields}
#define LIST(key, element) {key, PC_FIELD_LIST, element}
#define PRESENT(key) {key, PC_FIELD_PRESENT, NULL}

static const pc_field_schema_t s_boot[] = {VALUE("bootMode"), {0}};
const pc_field_schema_t pc_index_only[] = {VALUE("algorithmIndex"), {0}};
static const pc_field_schema_t s_power[] = {
    VALUE("memoryType"), VALUE("vdd1"), VALUE("vdd2"), VALUE("vddq"), {0}
};

/* JSON fields are dense; RK readback indices have a reserved slot. */
#define TIMING_VALUE(index, name) VALUE(name),
static const pc_field_schema_t s_timing[] = {RK_TIMING_FIELDS(TIMING_VALUE) VALUE("Freq"), {0}};
#undef TIMING_VALUE

uint16_t pc_timing_command(unsigned index)
{
#define SET_COMMAND(wire_index, name) (RK_CMD_SET_TIMING_BASE + wire_index),
    static const uint16_t commands[] = {RK_TIMING_FIELDS(SET_COMMAND)};
#undef SET_COMMAND
    return index < PC_TIMING_PARAMETER_COUNT ? commands[index] : 0U;
}
_Static_assert(sizeof(s_timing) / sizeof(s_timing[0]) == PC_TIMING_PARAMETER_COUNT + 2U,
               "RK timing count must match PC timing fields");

int pc_timing_field_index(const char *name)
{
    if (name) {
        for (int i = 0; s_timing[i].key; ++i) {
            if (strcmp(name, s_timing[i].key) == 0) return i;
        }
    }
    return -1;
}

#define START_FIELDS VALUE("algorithmType"), VALUE("algorithmName"), OBJECT("power", s_power), \
                     VALUE("reboot"), VALUE("bootMode"), OBJECT("TimingParameters", s_timing)
static const pc_field_schema_t s_algorithm[] = {
    START_FIELDS, VALUE("algorithmIndex"), VALUE("timeoutMs"), {0}
};
static const pc_field_schema_t s_slt[] = {START_FIELDS, PRESENT("algorithmIndex"), {0}};

static const pc_field_schema_t s_fail_chip[] = {VALUE("physicalAddr"), VALUE("mirrorIndex"), {0}};
static const pc_field_schema_t s_chip_element = OBJECT(NULL, s_fail_chip);
static const pc_field_schema_t s_round_end[] = {LIST("failChips", &s_chip_element), {0}};

static const pc_field_schema_t s_dut_element = VALUE(NULL);
static const pc_field_schema_t s_mirror[] = {VALUE("mirrorIndex"), LIST("dut", &s_dut_element), {0}};
static const pc_field_schema_t s_mirror_element = OBJECT(NULL, s_mirror);
#define SITE_FIELDS VALUE("testerId"), VALUE("siteId"), VALUE("siteEnabled")
static const pc_field_schema_t s_site[] = {SITE_FIELDS, PRESENT("dutEnabled"), {0}};
static const pc_field_schema_t s_site_on[] = {SITE_FIELDS, LIST("dutEnabled", &s_mirror_element), {0}};

#define AXIS_BOUNDS VALUE("type"), VALUE("min"), VALUE("max")
static const pc_field_schema_t s_stepped_axis[] = {AXIS_BOUNDS, VALUE("step"), {0}};
static const pc_field_schema_t s_frequency_axis[] = {AXIS_BOUNDS, {0}};
static const pc_field_schema_t s_axes[] = {
    OBJECT("x", s_stepped_axis), OBJECT("y", s_frequency_axis), OBJECT("z", s_stepped_axis), {0}
};
static const pc_field_schema_t s_shmoo[] = {
    VALUE("algorithmType"), VALUE("algorithmName"), VALUE("memoryType"), OBJECT("shmoo", s_axes), {0}
};

static const pc_field_schema_t *request_fields(uint16_t command)
{
    switch (command) {
    case PC_COMMAND_START_TEST:
    case PC_COMMAND_PARA_START:     return s_algorithm;
    case PC_COMMAND_SLT_START:      return s_slt;
    case PC_COMMAND_ROUND_END:      return s_round_end;
    case PC_COMMAND_SITE_ENABLE:    return s_site;
    case PC_COMMAND_SHMOO_START:    return s_shmoo;
    case PC_COMMAND_SET_BOOT_MODE:  return s_boot;
    case PC_COMMAND_SET_DDR_CONFIG: return s_power;
    default:                        return NULL;
    }
}

pc_json_result_t pc_request_parse_by_command(uint16_t command, const uint8_t *json,
                                            size_t length, cJSON **out)
{
    if (!out) return PC_JSON_ERROR_ARGUMENT;
    *out = NULL;
    const pc_field_schema_t *fields = request_fields(command);
    if (!fields) return PC_JSON_OK;

    pc_json_result_t result = pc_request_read_fields(json, length, fields, out);
    if (result == PC_JSON_OK && command == PC_COMMAND_SITE_ENABLE &&
        cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(*out, "siteEnabled"))) {
        /* dutEnabled 可以出现在 siteEnabled 之前。确认开站后才读取每组 DUT。 */
        cJSON_Delete(*out);
        *out = NULL;
        result = pc_request_read_fields(json, length, s_site_on, out);
    }
    return result;
}
