/* Bind test policy switches, clock and indicator outputs for the B1 target. */
#include "test_board.h"
#include "board_network_config.h"
#include "board_rk_config.h"
#include "b2_service.h"
#include "result_led.h"
#include "log_console.h"

const uint32_t test_chip_info_timeout_ms = B1_RK_CHIP_INFO_TIMEOUT_MS;
const bool test_slt_supported = B1_SERIAL_NET_KEEP_TCP != 0;

void test_board_clear_lights(void)
{
    const result_led_state_t off[RESULT_LED_TARGET_COUNT] = {RESULT_LED_OFF};
    (void)result_led_set_all(off);
}

/* 当前B1测试两组LPDDR，镜像0、1各对应一盏灯。第三组eMCP只供独立验灯使用。 */
static const result_led_target_t s_ddr_leds[] = {RESULT_LED_LPDDR0, RESULT_LED_LPDDR1};
_Static_assert(sizeof(s_ddr_leds) / sizeof(s_ddr_leds[0]) == PC_SITE_MIRROR_COUNT, "每个DDR镜像须显式映射到对应结果灯");

/* 只更新显示，不控制加热；调用前已校验完整失败清单，不逐芯片驱动GPIO。 */
bool test_board_round_lights(uint32_t failed_mask, int beginning)
{
    result_led_state_t states[RESULT_LED_TARGET_COUNT] = {RESULT_LED_OFF};
    uint8_t modes[B2_MIRROR_COUNT];
    uint8_t known = beginning ? b2_service_thermal_modes(modes) : 0U;
    for (size_t mirror = 0U; mirror < PC_SITE_MIRROR_COUNT; ++mirror) {
        uint32_t bit = 1U << mirror;
        if (beginning)
            states[s_ddr_leds[mirror]] = (known & bit) && modes[mirror] ? RESULT_LED_TEST_HOT : RESULT_LED_OFF;
        else states[s_ddr_leds[mirror]] = (failed_mask & bit) ? RESULT_LED_FAIL : RESULT_LED_PASS;
    }
    return result_led_set_all(states) == HAL_OK;
}

int test_board_update_modes(bool round_active, uint8_t mask, const uint8_t modes[3])
{
    if (mask >> B2_MIRROR_COUNT || !modes) return 0;
    for (size_t i = 0U; i < B2_MIRROR_COUNT; ++i)
        if ((mask & (1U << i)) && modes[i] > 1U) return 0;
    mask &= (1U << PC_SITE_MIRROR_COUNT) - 1U;
    if (!round_active || !mask) return 1;
    result_led_state_t states[RESULT_LED_TARGET_COUNT];
    if (result_led_get_all(states) != HAL_OK) return 0;
    for (size_t i = 0U; i < PC_SITE_MIRROR_COUNT; ++i)
        if (mask & (1U << i)) states[s_ddr_leds[i]] = modes[i] ? RESULT_LED_TEST_HOT : RESULT_LED_OFF;
    return result_led_set_all(states) == HAL_OK;
}

/* 开关只改变本轮执行副本；保留PC原文和解析校验，频率复用比较也使用实际目标。 */
pc_timing_parameters_t test_board_timing(const pc_timing_parameters_t *requested)
{
    pc_timing_parameters_t timing = *requested;
#if !B1_RK_TIMING_ENABLE
    timing.present = 0U;
#endif
#if !B1_RK_FREQ_ENABLE
    timing.frequency = -1;
#endif
    return timing;
}

void test_board_apply_site_outputs(uint8_t enabled, uint8_t mirror_mask)
{
    _Static_assert(RESULT_LED_LPDDR0 == 0 && RESULT_LED_LPDDR1 == 1 && PC_SITE_MIRROR_COUNT == 2U,
                   "当前B1将两个LPDDR镜像的dut[0]映射到结果灯位0和1");
    /* 010C屏蔽两颗DDR灯；保留开站时单独手动验eMCP灯的能力。 */
    uint32_t lights = enabled ? mirror_mask | (1U << RESULT_LED_EMCP) : 0U;
    log_console_set_site_enabled(enabled);
    result_led_set_site(enabled, lights);
}

/* B2 尚未分配时 assigned 为 0，此时启用校验的 ID 只检查物理范围。 */
static int matches_target_id(uint16_t requested, uint8_t assigned, uint8_t maximum)
{
    return requested > 0U && requested <= maximum && (assigned == 0U || requested == assigned);
}

bool test_board_site_matches(const pc_site_config_t *config)
{
    return (!B1_010C_CHECK_TESTER_ID ||
            matches_target_id(config->tester_id, b2_service_tester_id(), B2_TESTER_ID_MAX)) &&
           (!B1_010C_CHECK_SITE_ID || matches_target_id(config->site_id, b2_service_site_id(), B2_SITE_ID_MAX));
}
