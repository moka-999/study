#include "pc_device_commands.h"
#include "app_clock.h"
#include "pc_command.h"
#include "pc_command_response.h"
#include "pc_test_message.h"
#include "pc_power_reply.h"
#include "monitor_task.h"
#include <string.h>

#if defined(ENABLE_V2_POWER_SIMULATION) && ENABLE_V2_POWER_SIMULATION
#include "v2_power_sim.h"
/* 仅替换本文件的电源/测量依赖；正式监测任务、真实RK及Flash不变。 */
#define pc_power_state v2_power_sim_state
#define pc_power_on v2_power_sim_on
#define pc_boot_set v2_power_sim_set_boot
#define pc_boot_get v2_power_sim_get_boot
#define pc_ddr_set v2_power_sim_set_ddr
#define pc_sample_get v2_power_sim_latest
#else
#define pc_power_state pwr_ctrl_get_state
#define pc_power_on monitor_request_power_on
#define pc_boot_set monitor_set_boot_mode
#define pc_boot_get monitor_get_boot_mode
#define pc_ddr_set monitor_apply_ddr_config
#define pc_sample_get monitor_get_latest
#endif

static int add_i32_array(cJSON *object, const char *name, const int32_t values[MEMORY_MONITOR_RAIL_COUNT])
{
    cJSON *array = cJSON_AddArrayToObject(object, name);
    if (!array) return 0;
    for (size_t i = 0U; i < MEMORY_MONITOR_RAIL_COUNT; i++) {
        cJSON *number = cJSON_CreateNumber(values[i]);
        if (!number || !cJSON_AddItemToArray(array, number)) {
            cJSON_Delete(number);
            return 0;
        }
    }
    return 1;
}

static int add_number_array(cJSON *object, const char *name, const double values[MEMORY_MONITOR_RAIL_COUNT])
{
    cJSON *array = cJSON_AddArrayToObject(object, name);
    if (!array) return 0;
    for (size_t i = 0U; i < MEMORY_MONITOR_RAIL_COUNT; i++) {
        cJSON *number = cJSON_CreateNumber(values[i]);
        if (!number || !cJSON_AddItemToArray(array, number)) {
            cJSON_Delete(number);
            return 0;
        }
    }
    return 1;
}

/* 心跳没有必填字段，PC附带的标识不影响MCU回复空对象。 */
/*
 * 只暴露稳定的业务状态，不把内部等待阶段或PC6/PC7顺序泄漏到线协议。
 * 状态表与pwr_ctrl枚举按下标对应；两个上电等待阶段统一映射为starting。
 */
static const char *const s_power_state_names[] = {
    [PWR_CTRL_STATE_OFF] = "off",
    [PWR_CTRL_STATE_WAIT_FIRST_RAIL] = "starting",
    [PWR_CTRL_STATE_WAIT_SECOND_RAIL] = "starting",
#if !defined(B1_RK_UART)
    [PWR_CTRL_STATE_WAIT_DDR_READY] = "starting",
#endif
    [PWR_CTRL_STATE_ON] = "on",
#if !defined(B1_RK_UART)
    [PWR_CTRL_STATE_WAIT_DDR_OFF] = "stopping",
#endif
    [PWR_CTRL_STATE_WAIT_SECOND_RAIL_OFF] = "stopping",
    [PWR_CTRL_STATE_FAULT] = "fault",
};

_Static_assert(sizeof(s_power_state_names) / sizeof(s_power_state_names[0]) == PWR_CTRL_STATE_FAULT + 1U,
               "PC power state table must cover pwr_ctrl states");

static const char *power_state_name(pwr_ctrl_state_t state)
{
    if ((unsigned int)state >= sizeof(s_power_state_names) / sizeof(s_power_state_names[0]) ||
        s_power_state_names[state] == NULL) {
        return "fault";
    }
    return s_power_state_names[state];
}

/* 0x0503读取电源逻辑状态，实际电压由采样命令返回。 */
pc_dispatch_result_t pc_device_handle_query_power_status(const pc_protocol_frame_t *request, uint32_t mcu_tx_sequence,
                                                         const cJSON *root, pc_dispatch_response_t *response)
{
    cJSON *body = NULL;
    char json[192] = {0};
    pc_dispatch_result_t result;

    (void)request;
    (void)root;

    body = cJSON_CreateObject();
    if (!body || !cJSON_AddStringToObject(body, "powerState", power_state_name(pc_power_state())) ||
#if defined(ENABLE_V2_POWER_SIMULATION) && ENABLE_V2_POWER_SIMULATION
        !cJSON_AddNumberToObject(body, "powerCycleCount", v2_power_sim_cycles()) ||
#endif
        !cJSON_PrintPreallocated(body, json, sizeof(json), 0)) {
        cJSON_Delete(body);
        return PC_DISPATCH_ERROR;
    }

    result = pc_response_pack(PC_COMMAND_POWER_STATUS_RESP, mcu_tx_sequence, (const uint8_t *)json,
                              (uint32_t)strlen(json), response);
    cJSON_Delete(body);
    return result;
}

/* 先组好受理应答才启动业务。后续0006 completed/failed由next_response发送。 */
#if !defined(ENABLE_V2_POWER_SIMULATION) || !ENABLE_V2_POWER_SIMULATION
static pc_dispatch_result_t start_real_power(const pc_protocol_frame_t *request, uint32_t sequence,
                                             pc_power_action_t action, pc_dispatch_response_t *response)
{
    int result = pc_command_reply(request->command_id, sequence, "accepted", NULL, NULL, response);
    if (result != PC_DISPATCH_RESPONSE_READY) return result;
    business_error_t error = pc_power_service_start(action, NULL, 0U);
    if (error)
        return pc_command_reply(request->command_id, sequence, "failed", business_error_name(error), NULL, response);
    pc_power_reply_track(request->command_id, action);
    return result;
}
#endif

pc_dispatch_result_t pc_device_handle_power_on(const pc_protocol_frame_t *request, uint32_t mcu_tx_sequence,
                                               const cJSON *root, pc_dispatch_response_t *response)
{
    pwr_ctrl_state_t previous;

    (void)root;
    previous = pc_power_state();
    if (previous == PWR_CTRL_STATE_ON)
        return pc_command_reply(request->command_id, mcu_tx_sequence, "completed", NULL, NULL, response);

#if !defined(ENABLE_V2_POWER_SIMULATION) || !ENABLE_V2_POWER_SIMULATION
    return start_real_power(request, mcu_tx_sequence, PC_POWER_ON, response);
#else
    pwr_ctrl_result_t result = pc_power_on(app_now_ms());
    if (result == PWR_CTRL_OK)
        return pc_command_reply(request->command_id, mcu_tx_sequence, "accepted", NULL, NULL, response);
    if (result == PWR_CTRL_ERR_NOT_CONFIGURED)
        return pc_command_reply(request->command_id, mcu_tx_sequence, "failed", "notConfigured", NULL, response);
    if (result == PWR_CTRL_ERR_BUSY || result == PWR_CTRL_ERR_RESOURCE_BUSY) {
        return pc_command_reply(request->command_id, mcu_tx_sequence, "failed", "busy", NULL, response);
    }
    return pc_command_reply(request->command_id, mcu_tx_sequence, "failed", "executionFailed", NULL, response);
#endif
}

/*
 * 下电交给正式编排器直接关轨，不等待RK关机应答；在途互斥由分发入口检查。
 */
pc_dispatch_result_t pc_device_handle_power_off(const pc_protocol_frame_t *request, uint32_t mcu_tx_sequence,
                                                const cJSON *root, pc_dispatch_response_t *response)
{
    pwr_ctrl_state_t state;

    (void)root;
    state = pc_power_state();
    if (state == PWR_CTRL_STATE_OFF)
        return pc_command_reply(request->command_id, mcu_tx_sequence, "completed", NULL, NULL, response);
#if defined(ENABLE_V2_POWER_SIMULATION) && ENABLE_V2_POWER_SIMULATION
    v2_power_sim_off();
    return pc_command_reply(request->command_id, mcu_tx_sequence, "completed", NULL, NULL, response);
#else
    return start_real_power(request, mcu_tx_sequence, PC_POWER_OFF, response);
#endif
}

/* 冷重启保留训练目标和当前Boot设置；直接关电、等待、上电和本轮心跳确认逐步推进。 */
pc_dispatch_result_t pc_device_handle_reset_rk(const pc_protocol_frame_t *request, uint32_t mcu_tx_sequence,
                                               const cJSON *root, pc_dispatch_response_t *response)
{

    (void)root;
#if defined(ENABLE_V2_POWER_SIMULATION) && ENABLE_V2_POWER_SIMULATION
    pwr_ctrl_state_t state = pc_power_state();
    if (state == PWR_CTRL_STATE_ON) {
        v2_power_sim_restart();
        return pc_command_reply(request->command_id, mcu_tx_sequence, "completed", NULL, NULL, response);
    }
    if (state == PWR_CTRL_STATE_OFF)
        return pc_command_reply(request->command_id, mcu_tx_sequence, "failed", "invalidState", NULL, response);
    if (state == PWR_CTRL_STATE_FAULT)
        return pc_command_reply(request->command_id, mcu_tx_sequence, "failed", "executionFailed", NULL, response);
    return pc_command_reply(request->command_id, mcu_tx_sequence, "failed", "busy", NULL, response);
#else
    return start_real_power(request, mcu_tx_sequence, PC_POWER_RESTART, response);
#endif
}

pc_dispatch_result_t pc_device_handle_set_boot_mode(const pc_protocol_frame_t *request, uint32_t mcu_tx_sequence,
                                                    const cJSON *root, pc_dispatch_response_t *response)
{
    monitor_boot_result_t result;
    boot_mode_t mode;
    const cJSON *field = cJSON_GetObjectItemCaseSensitive(root, "bootMode");
    if (pc_boot_mode_parse(cJSON_GetStringValue(field), &mode) != 0) {
        return pc_command_reply(request->command_id, mcu_tx_sequence, "failed", "invalidArgument", NULL, response);
    }

    result = pc_boot_set(mode);
    /* 参数/状态/锁忙拒绝未写DAC；成功或不确定的写失败才使旧启动配置失效。 */
    if (result != MONITOR_BOOT_ERR_PARAM && result != MONITOR_BOOT_ERR_STATE && result != MONITOR_BOOT_ERR_BUSY)
        pc_power_service_invalidate();
    if (result == MONITOR_BOOT_OK)
        return pc_command_reply(request->command_id, mcu_tx_sequence, "completed", NULL, NULL, response);
    if (result == MONITOR_BOOT_ERR_STATE)
        return pc_command_reply(request->command_id, mcu_tx_sequence, "failed", "invalidState", NULL, response);
    if (result == MONITOR_BOOT_ERR_BUSY)
        return pc_command_reply(request->command_id, mcu_tx_sequence, "failed", "busy", NULL, response);
    if (result == MONITOR_BOOT_ERR_PARAM)
        return pc_command_reply(request->command_id, mcu_tx_sequence, "failed", "invalidArgument", NULL, response);
    return pc_command_reply(request->command_id, mcu_tx_sequence, "failed", "executionFailed", NULL, response);
}

pc_dispatch_result_t pc_device_handle_query_boot_mode(const pc_protocol_frame_t *request, uint32_t mcu_tx_sequence,
                                                      const cJSON *root, pc_dispatch_response_t *response)
{
    monitor_boot_result_t load_result;
    boot_mode_t mode;
    uint16_t target_mv;
    cJSON *body = NULL;
    char json[224] = {0};
    pc_dispatch_result_t result;

    (void)root;
    load_result = pc_boot_get(&mode, &target_mv);
    if (load_result == MONITOR_BOOT_ERR_NOT_SET) {
        return pc_command_reply(request->command_id, mcu_tx_sequence, "failed", "notConfigured", NULL, response);
    }
    if (load_result == MONITOR_BOOT_ERR_BUSY) {
        return pc_command_reply(request->command_id, mcu_tx_sequence, "failed", "busy", NULL, response);
    }
    const char *name = load_result == MONITOR_BOOT_OK ? pc_boot_mode_name(mode) : NULL;
    if (!name) {
        return pc_command_reply(request->command_id, mcu_tx_sequence, "failed", "executionFailed", NULL, response);
    }

    body = cJSON_CreateObject();
    if (!body || !cJSON_AddStringToObject(body, "bootMode", name) ||
        !cJSON_AddNumberToObject(body, "targetMv", target_mv) ||
        !cJSON_PrintPreallocated(body, json, sizeof(json), 0)) {
        cJSON_Delete(body);
        return PC_DISPATCH_ERROR;
    }
    result = pc_response_pack(PC_COMMAND_BOOT_MODE_RESP, mcu_tx_sequence, (const uint8_t *)json, (uint32_t)strlen(json),
                              response);
    cJSON_Delete(body);
    return result;
}

/*
 * 0x0509固定memoryType及字符串mV的vdd1/vdd2/vddq，与0103共用精确编码校验。
 * B1在OFF时只保存下次上电目标；ON时同类型立即调压，不覆盖已保存的训练目标。
 */
pc_dispatch_result_t pc_device_handle_set_ddr_config(const pc_protocol_frame_t *request, uint32_t mcu_tx_sequence,
                                                     const cJSON *root, pc_dispatch_response_t *response)
{
    int16_t steps[DDR_RAIL_COUNT];
    uint16_t target_mv[DDR_RAIL_COUNT];
    const char *memory_type;
    pwr_ctrl_result_t result;

    if (pc_power_parse(root, &memory_type, steps, target_mv) != PC_TEST_JSON_OK) {
        return pc_command_reply(request->command_id, mcu_tx_sequence, "failed", "invalidArgument", NULL, response);
    }

    ddr_memory_type_t type = strcmp(memory_type, "LPDDR4") == 0 ? DDR_MEMORY_LPDDR4 : DDR_MEMORY_LPDDR4X;
    result = pc_ddr_set(type, steps);
    /* 明确未执行的拒绝保留标记；成功、故障及未知返回可能已改变供电条件。 */
    if (result != PWR_CTRL_ERR_PARAM && result != PWR_CTRL_ERR_NOT_CONFIGURED && result != PWR_CTRL_ERR_BUSY &&
        result != PWR_CTRL_ERR_RESOURCE_BUSY)
        pc_power_service_invalidate();
    if (result == PWR_CTRL_OK)
        return pc_command_reply(request->command_id, mcu_tx_sequence, "completed", NULL, NULL, response);
    if (result == PWR_CTRL_ERR_PARAM)
        return pc_command_reply(request->command_id, mcu_tx_sequence, "failed", "invalidArgument", NULL, response);
    if (result == PWR_CTRL_ERR_BUSY)
        return pc_command_reply(request->command_id, mcu_tx_sequence, "failed", "invalidState", NULL, response);
    if (result == PWR_CTRL_ERR_RESOURCE_BUSY)
        return pc_command_reply(request->command_id, mcu_tx_sequence, "failed", "busy", NULL, response);
    return pc_command_reply(request->command_id, mcu_tx_sequence, "failed", "executionFailed", NULL, response);
}

/* 0x0601只复制监测任务发布的快照，TCP任务绝不直接访问PAC/TPS/AD。 */
pc_dispatch_result_t pc_device_handle_query_power_monitor(const pc_protocol_frame_t *request, uint32_t mcu_tx_sequence,
                                                          const cJSON *root, pc_dispatch_response_t *response)
{
    monitor_snapshot_t snapshot;
    cJSON *body = NULL;
    char json[PC_DISPATCH_RESPONSE_CAPACITY - PC_PROTOCOL_HEADER_SIZE] = {0};
    uint8_t valid_mask;
    double current_ma[MEMORY_MONITOR_RAIL_COUNT];
    double power_mw[MEMORY_MONITOR_RAIL_COUNT];
    pc_dispatch_result_t result;

    (void)root;
    if (!pc_sample_get(&snapshot)) {
        return pc_command_reply(request->command_id, mcu_tx_sequence, "failed", "executionFailed", NULL, response);
    }

    /* 首版只公开实际电压及IDD/功率；TPS STATUS是读清事件，暂不伪装成健康态。 */
    valid_mask = snapshot.memory.valid_mask & (MEMORY_MONITOR_VALID_VOLTAGE | MEMORY_MONITOR_VALID_IDD);
    body = cJSON_CreateObject();
    if (!body || !cJSON_AddNumberToObject(body, "sampleAgeMs", (uint32_t)(app_now_ms() - snapshot.timestamp_ms)) ||
        !cJSON_AddStringToObject(body, "samplePowerState", power_state_name(snapshot.power_state)) ||
        !cJSON_AddNumberToObject(body, "validMask", valid_mask)) {
        cJSON_Delete(body);
        return PC_DISPATCH_ERROR;
    }

    /* 未置位的整组字段直接省略，不能把清零缓冲冒充0V或0mA实测值。 */
    if ((valid_mask & MEMORY_MONITOR_VALID_VOLTAGE) != 0U &&
        !add_i32_array(body, "voltageMv", snapshot.memory.voltage_mv)) {
        cJSON_Delete(body);
        return PC_DISPATCH_ERROR;
    }
    if ((valid_mask & MEMORY_MONITOR_VALID_IDD) != 0U) {
        for (size_t rail = 0U; rail < MEMORY_MONITOR_RAIL_COUNT; rail++) {
            /* 内部保留µA，只在JSON边界换成mA数值，避免提前舍掉小电流。 */
            current_ma[rail] = (double)snapshot.memory.idd[rail].current_ua / 1000.0;
            power_mw[rail] = snapshot.memory.idd[rail].power_mw;
        }
        if (!add_number_array(body, "currentMa", current_ma) || !add_number_array(body, "powerMw", power_mw)) {
            cJSON_Delete(body);
            return PC_DISPATCH_ERROR;
        }
    }

#if defined(ENABLE_V2_POWER_SIMULATION) && ENABLE_V2_POWER_SIMULATION
    if (!v2_power_sim_add_statistics(body)) {
        cJSON_Delete(body);
        return PC_DISPATCH_ERROR;
    }
#elif defined(B1_RK_UART)
    idd_stats_t stats;
    if (!monitor_idd_get(&stats) || !pc_test_add_statistics(body, &stats)) {
        cJSON_Delete(body);
        return PC_DISPATCH_ERROR;
    }
#endif
    if (!cJSON_PrintPreallocated(body, json, sizeof(json), 0)) {
        cJSON_Delete(body);
        return PC_DISPATCH_ERROR;
    }
    result = pc_response_pack(PC_COMMAND_POWER_MONITOR_RESP, mcu_tx_sequence, (const uint8_t *)json,
                              (uint32_t)strlen(json), response);
    cJSON_Delete(body);
    return result;
}
