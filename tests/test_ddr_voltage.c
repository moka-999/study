/* 运行实际 Shmoo 解析/遍历、训练目标校验和 DDR/TPS 写入路径，仅替换 I2C 总线。 */
#include "board_interfaces.h"
#include "ddr_power.h"
#include "pc_shmoo.h"
#include <stdio.h>
#include <string.h>

#define CHECK(expr)                                                                                                    \
    do {                                                                                                               \
        if (!(expr)) return __LINE__;                                                                                  \
    } while (0)

static struct {
    const i2c_if_t *bus;
    uint8_t addr, reg, code;
    unsigned calls;
} last_write;

static int capture_write(i2c_if_t *bus, uint8_t addr, uint8_t reg, uint8_t code)
{
    last_write.bus = bus;
    last_write.addr = addr;
    last_write.reg = reg;
    last_write.code = code;
    ++last_write.calls;
    return IF_OK;
}

i2c_if_t i2c1_if = {.write_reg = capture_write};
i2c_if_t i2c2_if = {.write_reg = capture_write};
i2c_if_t i2c4_if = {.write_reg = capture_write};

static int parse_axis(const char *rail, const char *min, const char *max, const char *step, pc_shmoo_plan_t *plan)
{
    char json[256];
    int length = snprintf(json, sizeof(json),
                          "{\"algorithmType\":\"functional\",\"algorithmName\":\"mats\",\"shmoo\":{"
                          "\"x\":{\"type\":\"%s\",\"min\":%s,\"max\":%s,\"step\":%s},"
                          "\"y\":{\"type\":\"Freq\",\"min\":-1,\"max\":-1}}}",
                          rail, min, max, step);
    if (length <= 0 || (size_t)length >= sizeof(json)) return -1;
    cJSON *root = cJSON_Parse(json);
    if (!root) return -1;
    business_error_t error = pc_shmoo_parse(root, plan);
    int result = error == BUSINESS_OK ? 1 : error == BUSINESS_INVALID_ARGUMENT ? 0 : -1;
    cJSON_Delete(root);
    return result;
}

int test_ddr_voltage(void)
{
    static const struct {
        const char *rail, *min, *max, *step;
        unsigned zero_mv, step_mv, addr;
        i2c_if_t *bus;
    } cases[] = {
        {"Vdd1", "800", "3350", "10", 800, 10, 0x49, &i2c1_if},
        {"vdd2", "400", "1675", "5", 400, 5, 0x41, &i2c2_if},
        {"vddq", "400", "1675", "5", 400, 5, 0x4f, &i2c4_if},
    };
    pc_shmoo_plan_t plan;
    pc_timing_parameters_t timing = {0};
    for (unsigned rail = 0; rail < DDR_RAIL_COUNT; ++rail) {
        pc_power_target_t target = {.memory_type = DDR_MEMORY_LPDDR4X, .mv = {1800, 1100, 600}};
        CHECK(parse_axis(cases[rail].rail, cases[rail].min, cases[rail].max, cases[rail].step, &plan) == 1);
        for (unsigned code = 0; code <= UINT8_MAX; ++code) {
            pc_shmoo_apply(&plan, &target, &timing);
            CHECK(target.mv[rail] == cases[rail].zero_mv + code * cases[rail].step_mv);
            unsigned calls = last_write.calls;
            CHECK(ddr_power_configure_training(target.memory_type, target.mv) == IF_OK);
            CHECK(ddr_power_get_training_mv(rail) == target.mv[rail]);
            CHECK(ddr_power_set(1U << rail, target.mv) == IF_OK);
            CHECK(last_write.calls == calls + 1 && last_write.bus == cases[rail].bus);
            CHECK(last_write.addr == cases[rail].addr && last_write.reg == 0x01);
            CHECK(last_write.code == code && ddr_power_get_mv(rail) == target.mv[rail]);
            CHECK(pc_shmoo_is_last(&plan) == (code == UINT8_MAX));
            pc_shmoo_advance(&plan);
        }
        unsigned calls = last_write.calls;
        uint16_t previous = target.mv[rail];
        target.mv[rail] = (uint16_t)(previous - 1);
        CHECK(ddr_power_set(1U << rail, target.mv) == IF_ERR);
        CHECK(ddr_power_configure_training(target.memory_type, target.mv) == IF_ERR);
        CHECK(last_write.calls == calls && ddr_power_get_mv(rail) == previous);
        CHECK(ddr_power_get_training_mv(rail) == previous);
    }
    /* max 只是扫描上界，不必能编码。单点轴允许用不到的非整档 step。 */
    CHECK(parse_axis("vdd1", "800", "819", "10", &plan) == 1);
    CHECK(!pc_shmoo_is_last(&plan));
    pc_shmoo_advance(&plan);
    CHECK(plan.axes[0].current == 810 && pc_shmoo_is_last(&plan));
    CHECK(parse_axis("vdd1", "800", "804", "7", &plan) == 1 && pc_shmoo_is_last(&plan));
    CHECK(parse_axis("vdd1", "800", "807", "7", &plan) == 0);
    CHECK(parse_axis("vdd1", "801", "820", "10", &plan) == 0);
    CHECK(parse_axis("vddq", "395", "405", "5", &plan) == 0);
    CHECK(parse_axis("vdd1", "800", "3351", "10", &plan) == 0);
    CHECK(parse_axis("vdd1", "66336", "66336", "10", &plan) == 0);
    CHECK(parse_axis("vdd1", "800", "3350", "9007199254740991", &plan) == 1);
    CHECK(pc_shmoo_is_last(&plan));
    /* 通用 TPS 驱动还支持 x0.5，每 2 个码对应 5 个整数 mV。 */
    tps62868_t half = {.bus = &i2c1_if, .factor_x10 = TPS62868_FACTOR_0X5};
    CHECK(tps62868_set_vout1(&half, 200) == IF_OK && last_write.code == 0);
    CHECK(tps62868_set_vout1(&half, 205) == IF_OK && last_write.code == 2);
    unsigned calls = last_write.calls;
    CHECK(tps62868_set_vout1(&half, 201) == IF_ERR);
    half.factor_x10 = 0;
    CHECK(tps62868_set_vout1(&half, 400) == IF_ERR && last_write.calls == calls);
    CHECK(ddr_power_select_memory_type(DDR_MEMORY_LPDDR4X) == IF_OK);
    return 0;
}
