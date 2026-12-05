#include "pc_dispatch.h"
#include "pc_session.h"
#ifdef B1_MAINTENANCE
#include "b1_maintenance.h"
#endif
#include "handoff_mcu.h"

#include "pc_command.h"
#include "pc_command_response.h"
#include "pc_request_schema.h"
#include "pc_test_message.h"
#include "pc_tester_info.h"
#include "pc_device_commands.h"
#include "result_led.h"
#include "pc_test_service.h"
#include "test_execution.h"
#include "pc_site_control.h"
#include "pc_power_service.h"
#if defined(B1_RK_UART)
#include "rk_task_control.h"
#endif
#if defined(ENABLE_RK_GATEWAY_TEST) && ENABLE_RK_GATEWAY_TEST
#include "rk_gateway_test.h"
#endif

#include <string.h>

/*
 * 每个命令处理函数只负责本命令的字段校验和本地响应。
 * request/root均为借用：root由分发入口统一释放，处理函数不得释放或保存它。
 * response由TCP任务提供；需要回复时填入完整PDU，不在这里调用socket或RK。
 */
typedef pc_dispatch_result_t (*pc_command_handler_t)(
    const pc_protocol_frame_t *request,
    uint32_t mcu_tx_sequence,
    const cJSON *root,
    pc_dispatch_response_t *response);

typedef struct {
    uint16_t command_id;           /* 查找键：PC协议的CommandID，不是RK命令号。 */
    pc_command_handler_t handler; /* 命中后调用的唯一处理函数。 */
} pc_command_entry_t;

/*
 * 已收齐且帧头有效的请求，JSON或业务参数错误统一使用0x0006返回，不能把
 * 可定位的坏帧升级为TCP断连。失败固定status=failed；同步控制完成统一返回
 * status=completed，避免各命令自行发明应答外形。
 */
static pc_dispatch_result_t build_command_failure_with_index(
    const pc_protocol_frame_t *request,
    uint32_t mcu_tx_sequence,
    const char *error_code,
    const uint32_t *algorithm_index,
    pc_dispatch_response_t *response)
{
    if (!request || !error_code) return PC_DISPATCH_ERROR;
    return pc_command_reply(request->command_id, mcu_tx_sequence, "failed", error_code, algorithm_index, response);
}

/* 非测试命令没有算法计划项编号，保留既有错误响应合同。 */
static pc_dispatch_result_t build_command_failure(
    const pc_protocol_frame_t *request,
    uint32_t mcu_tx_sequence,
    const char *error_code,
    pc_dispatch_response_t *response)
{
    return build_command_failure_with_index(request, mcu_tx_sequence,
                                            error_code, NULL, response);
}

/* 拒绝请求时仅 FUNC/PARA 需要回显唯一有效的算法编号，不解析其余配置。 */
static pc_dispatch_result_t reject_request(const pc_protocol_frame_t *request,
    uint32_t sequence, const char *error, pc_dispatch_response_t *response)
{
    if (request->command_id != PC_COMMAND_START_TEST && request->command_id != PC_COMMAND_PARA_START)
        return build_command_failure(request, sequence, error, response);

    cJSON *fields = NULL;
    uint32_t index;
    int has_index = pc_request_read_fields(request->json, request->json_length, pc_index_only, &fields) == PC_JSON_OK &&
                    pc_test_start_read_index(fields, &index) == PC_TEST_JSON_OK;
    cJSON_Delete(fields);
    return build_command_failure_with_index(request, sequence, error, has_index ? &index : NULL, response);
}

static pc_dispatch_result_t build_command_status(
    const pc_protocol_frame_t *request,
    uint32_t mcu_tx_sequence,
    const char *status,
    pc_dispatch_response_t *response)
{
    if (!request) return PC_DISPATCH_ERROR;
    return pc_command_reply(request->command_id, mcu_tx_sequence, status, NULL, NULL, response);
}

/* 同步控制已完成；异步电源请求则使用accepted并由PC继续查询状态。 */
static pc_dispatch_result_t build_command_success(
    const pc_protocol_frame_t *request,
    uint32_t mcu_tx_sequence,
    pc_dispatch_response_t *response)
{
    return build_command_status(request, mcu_tx_sequence,
                                "completed", response);
}

static pc_dispatch_result_t build_command_accepted(
    const pc_protocol_frame_t *request,
    uint32_t mcu_tx_sequence,
    pc_dispatch_response_t *response)
{
    return build_command_status(request, mcu_tx_sequence,
                                "accepted", response);
}

static pc_dispatch_result_t handle_client_heartbeat(
    const pc_protocol_frame_t *request,
    uint32_t mcu_tx_sequence,
    const cJSON *root,
    pc_dispatch_response_t *response)
{
    static const uint8_t empty_json[] = {'{', '}'};
    (void)request;
    (void)root;
    return pc_response_pack(PC_COMMAND_SERVER_HEARTBEAT, mcu_tx_sequence, empty_json, sizeof(empty_json), response);
}

/* 查询测试仪信息：每次从W25Q256读取有效FRU，再生成三个已冻结字段。 */
static pc_dispatch_result_t handle_query_tester_info(
    const pc_protocol_frame_t *request,
    uint32_t mcu_tx_sequence,
    const cJSON *root,
    pc_dispatch_response_t *response)
{
    fru_info_t fru;
    cJSON *info = NULL;
    char json[192] = {0};
    pc_dispatch_result_t result;

    (void)root;
    if (pc_tester_info_load(&fru) != 0) {
        return build_command_failure(request, mcu_tx_sequence,
                                     "executionFailed", response);
    }

    /* info是本函数创建的响应对象，与借用的请求root分开管理。 */
    info = cJSON_CreateObject();
    if (!info ||
        !cJSON_AddStringToObject(info, "testerName", fru.tester_name) ||
        !cJSON_AddStringToObject(info, "testerVersion", fru.hardware_revision) ||
        !cJSON_AddStringToObject(info, "testBoard", fru.test_board) ||
        !cJSON_PrintPreallocated(info, json, sizeof(json), 0)) {
        cJSON_Delete(info);
        return PC_DISPATCH_ERROR;
    }

    result = pc_response_pack(PC_COMMAND_TESTER_INFO_RESP, mcu_tx_sequence, (const uint8_t *)json,
                              (uint32_t)strlen(json), response);
    cJSON_Delete(info);
    return result;
}

/* 只允许MCU发送的响应命令若从PC收到，统一报告方向错误。 */
static pc_dispatch_result_t reject_response_command(
    const pc_protocol_frame_t *request,
    uint32_t mcu_tx_sequence,
    const cJSON *root,
    pc_dispatch_response_t *response)
{
    (void)root;
    return build_command_failure(request, mcu_tx_sequence,
                                 "invalidDirection", response);
}

/* 先完整校验；外部已启动模式交给正式RK业务，其余仍由电源/ready合同门控。 */
static pc_dispatch_result_t handle_start_test(
    const pc_protocol_frame_t *request,
    uint32_t mcu_tx_sequence,
    const cJSON *root,
    pc_dispatch_response_t *response)
{
    pc_test_start_view_t start;
    uint32_t index;
    const uint32_t *valid_index =
        pc_test_start_read_index(root, &index) == PC_TEST_JSON_OK ? &index : NULL;
    const char *error_code = "invalidArgument";

    if (pc_test_start_parse(root, &start) == PC_TEST_JSON_OK) {
#if defined(ENABLE_RK_GATEWAY_TEST) && ENABLE_RK_GATEWAY_TEST
        if (request->command_id == PC_COMMAND_START_TEST && !start.external_ready)
            return rk_gateway_test_start(&start, mcu_tx_sequence, response);
        error_code = "notSupported";
#else
        return pc_test_service_start(request->command_id, &start, mcu_tx_sequence, response);
#endif
    }
    return build_command_failure_with_index(request, mcu_tx_sequence,
                                            error_code, valid_index, response);
}

static pc_dispatch_result_t handle_shmoo_start(
    const pc_protocol_frame_t *request, uint32_t sequence,
    const cJSON *root, pc_dispatch_response_t *response)
{
    (void)request;
    return pc_test_shmoo_start(root, sequence, response);
}

/* 停止单项执行但不结束整轮；只在真实OFF及RK清理完成后异步回复0006。 */
static pc_dispatch_result_t handle_stop_test(const pc_protocol_frame_t *request,
    uint32_t sequence, const cJSON *root, pc_dispatch_response_t *response)
{
    (void)root;
    business_error_t error = pc_test_service_stop();
    if (error) return build_command_failure(request, sequence, business_error_name(error), response);
    pc_session_cancel_power_replies();
    return PC_DISPATCH_NO_RESPONSE;
}

static pc_dispatch_result_t handle_site_enable(const pc_protocol_frame_t *request,
    uint32_t sequence, const cJSON *root, pc_dispatch_response_t *response)
{
    pc_site_config_t config;
    int deferred;
    if (pc_site_config_parse(root, &config) != PC_TEST_JSON_OK)
        return build_command_failure(request, sequence, "invalidArgument", response);
    business_error_t error = pc_site_configure(&config, &deferred);
    if (error) return build_command_failure(request, sequence, business_error_name(error), response);
    if (!pc_site_enabled()) pc_session_cancel_power_replies();
    return deferred ? build_command_accepted(request, sequence, response)
                    : build_command_success(request, sequence, response);
}

/* 整轮命令只在完整校验之后提交业务，避免半张失败清单部分改变灯态。 */
static pc_dispatch_result_t handle_round_begin(const pc_protocol_frame_t *request,
    uint32_t sequence, const cJSON *root, pc_dispatch_response_t *response)
{
    (void)request;
    (void)root;
    return pc_test_round_begin(sequence, response);
}

static pc_dispatch_result_t handle_round_end(const pc_protocol_frame_t *request,
    uint32_t sequence, const cJSON *root, pc_dispatch_response_t *response)
{
    uint32_t failed_mask;
    if (pc_round_end_parse(root, RESULT_LED_TARGET_COUNT, &failed_mask) != PC_TEST_JSON_OK)
        return build_command_failure(request, sequence, "invalidArgument", response);
    pc_dispatch_result_t result = pc_test_round_end(failed_mask, sequence, response);
    if (result == PC_DISPATCH_NO_RESPONSE) pc_session_cancel_power_replies();
    return result;
}

static pc_dispatch_result_t handle_slt_start(const pc_protocol_frame_t *request,
    uint32_t sequence, const cJSON *root, pc_dispatch_response_t *response)
{
    pc_test_start_view_t start;
    if (pc_slt_start_parse(root, &start) != PC_TEST_JSON_OK)
        return build_command_failure(request, sequence, "invalidArgument", response);
    return pc_test_slt_start(&start, sequence, response);
}

/*
 * PC命令表：新增命令时编写一个处理函数，并在此添加一项，CommandID不可重复。
 * 当前合同按CommandID查找；ServiceID已在帧状态机固定校验为0。
 * 命令集合在编译时确定，使用只读表，无需启动注册或额外RAM登记表。
 * 反向命令显式返回invalidDirection；未登记命令返回notSupported。
 */
static const pc_command_entry_t s_command_table[] = {
    {PC_COMMAND_SERVER_HEARTBEAT, reject_response_command},   /* MCU -> PC，拒收。 */
    {PC_COMMAND_CLIENT_HEARTBEAT, handle_client_heartbeat},   /* PC -> MCU，回复{}。 */
    {PC_COMMAND_COMMAND_RESP, reject_response_command},       /* MCU -> PC，拒收。 */
    {PC_COMMAND_QUERY_TESTER_INFO, handle_query_tester_info}, /* PC -> MCU，读取FRU。 */
    {PC_COMMAND_TESTER_INFO_RESP, reject_response_command},   /* MCU -> PC，拒收。 */
    {PC_COMMAND_START_TEST, handle_start_test},               /* 轮内FUNC，最终上报0105。 */
    {PC_COMMAND_STOP_TEST, handle_stop_test},                 /* 中止执行并关RK，保留整轮。 */
    {PC_COMMAND_TEST_RESULT_REPORT, reject_response_command}, /* MCU→PC，拒收。 */
    {PC_COMMAND_ROUND_BEGIN, handle_round_begin},             /* 建立当前连接的整轮。 */
    {PC_COMMAND_ROUND_END, handle_round_end},                 /* 汇总灯、停止当前测试并下电。 */
    {PC_COMMAND_PARA_START, handle_start_test},               /* 轮内PARA，最终上报0109。 */
    {PC_COMMAND_PARA_RESULT, reject_response_command},        /* MCU→PC，拒收。 */
    {PC_COMMAND_SLT_START, handle_slt_start},                 /* 电源/Boot准备，不等待RK。 */
    {PC_COMMAND_SITE_ENABLE, handle_site_enable},    /* 站点开关与两镜像DUT灯，不受算法busy限制。 */
    {PC_COMMAND_CHIP_INFO, reject_response_command}, /* 010D仅由MCU主动上报。 */
    {PC_COMMAND_SHMOO_START, handle_shmoo_start},
    {PC_COMMAND_SHMOO_RESULT, reject_response_command},
    {PC_COMMAND_POWER_ON, pc_device_handle_power_on},   /* 非阻塞上电请求。 */
    {PC_COMMAND_POWER_OFF, pc_device_handle_power_off}, /* 直接关电，仍须通过在途互斥。 */
    {PC_COMMAND_QUERY_POWER_STATUS, pc_device_handle_query_power_status},   /* PC -> MCU，只读。 */
    {PC_COMMAND_POWER_STATUS_RESP, reject_response_command},                /* MCU -> PC，拒收。 */
    {PC_COMMAND_RESET_RK, pc_device_handle_reset_rk},                       /* 冷重启并等待普通心跳。 */
    {PC_COMMAND_SET_BOOT_MODE, pc_device_handle_set_boot_mode},             /* OFF状态写Boot DAC。 */
    {PC_COMMAND_QUERY_BOOT_MODE, pc_device_handle_query_boot_mode},         /* 查询已配置模式。 */
    {PC_COMMAND_BOOT_MODE_RESP, reject_response_command},                   /* MCU -> PC，拒收。 */
    {PC_COMMAND_SET_DDR_CONFIG, pc_device_handle_set_ddr_config},           /* 选择类型/三轨拉偏。 */
    {PC_COMMAND_QUERY_POWER_MONITOR, pc_device_handle_query_power_monitor}, /* 读取缓存快照。 */
    {PC_COMMAND_POWER_MONITOR_RESP, reject_response_command},               /* MCU -> PC，拒收。 */
};

pc_dispatch_result_t pc_dispatch_handle(
    const pc_protocol_frame_t *request,
    uint32_t mcu_tx_sequence,
    pc_dispatch_response_t *response)
{
    cJSON *root = NULL;
    pc_dispatch_result_t result = PC_DISPATCH_NO_RESPONSE;
    uint8_t command_matched = 0U;

    if (!request || !response) return PC_DISPATCH_ERROR;
    /* 即使本次不响应或报错，也不能让TCP任务误发上一次留下的PDU。 */
    response->length = 0U;

    if (!pc_site_enabled() && request->command_id != PC_COMMAND_SITE_ENABLE &&
        request->command_id != PC_COMMAND_CLIENT_HEARTBEAT) {
        return reject_request(request, mcu_tx_sequence, "siteDisabled", response);
    }

#ifdef B1_MAINTENANCE
    if (b1_maintenance_active()) {
        switch (request->command_id) {
        case PC_COMMAND_ROUND_BEGIN: case PC_COMMAND_ROUND_END: case PC_COMMAND_START_TEST:
        case PC_COMMAND_STOP_TEST: case PC_COMMAND_PARA_START: case PC_COMMAND_SLT_START:
        case PC_COMMAND_SHMOO_START: case PC_COMMAND_SITE_ENABLE: case PC_COMMAND_POWER_ON:
        case PC_COMMAND_POWER_OFF: case PC_COMMAND_RESET_RK: case PC_COMMAND_SET_BOOT_MODE:
        case PC_COMMAND_SET_DDR_CONFIG:
            return reject_request(request, mcu_tx_sequence, "busy", response);
        }
    }
#endif

    /* 算法在途或超时后执行状态未知时，禁止会改变运行环境的业务。
     * 查询/心跳仍可用，不影响正在执行的算法。
     */
    static const uint16_t test_conflicts[] = {
        PC_COMMAND_POWER_ON, PC_COMMAND_POWER_OFF, PC_COMMAND_RESET_RK,
        PC_COMMAND_SET_BOOT_MODE, PC_COMMAND_SET_DDR_CONFIG,
    };
    int setting = 0;
#if defined(B1_RK_UART)
    setting = rk_task_set_pending();
    if (setting && (request->command_id == PC_COMMAND_START_TEST || request->command_id == PC_COMMAND_PARA_START ||
                    request->command_id == PC_COMMAND_SLT_START || request->command_id == PC_COMMAND_SHMOO_START)) {
        return reject_request(request, mcu_tx_sequence, "busy", response);
    }
#endif
    if (setting || pc_test_service_busy() || pc_power_service_busy()) {
        int conflict = 0;
        for (size_t i = 0U; i < sizeof(test_conflicts) / sizeof(test_conflicts[0]); ++i)
            if (request->command_id == test_conflicts[i]) conflict = 1;
        if (conflict) {
            return build_command_failure(request, mcu_tx_sequence, "busy", response);
        }
    }

    /* 手动交接期间保留查询；ARMED可0501/Boot/电压启动，0505仍拒绝以免等SPL心跳。 */
    if (handoff_mcu_busy()) {
        int conflict = request->command_id == PC_COMMAND_RESET_RK;
        for (size_t i = 0U; i < sizeof(test_conflicts) / sizeof(test_conflicts[0]); ++i)
            if (request->command_id == test_conflicts[i] &&
                !handoff_mcu_power_allowed(request->command_id == PC_COMMAND_POWER_OFF)) conflict = 1;
        if (conflict) {
            return build_command_failure(request, mcu_tx_sequence, "busy", response);
        }
    }

    /* 小表顺序查找，命中只执行一次；未命中返回notSupported，不隐式转发RK。 */
    for (size_t i = 0U; i < sizeof(s_command_table) / sizeof(s_command_table[0]); i++) {
        if (s_command_table[i].command_id == request->command_id) {
            command_matched = 1U;
            if (pc_request_parse_by_command(request->command_id, request->json,
                                            request->json_length, &root) != PC_JSON_OK)
                return reject_request(request, mcu_tx_sequence, "invalidArgument", response);
            result = s_command_table[i].handler(request, mcu_tx_sequence,
                                                root, response);
            break;
        }
    }

    if (!command_matched) {
        result = build_command_failure(request, mcu_tx_sequence,
                                       "notSupported", response);
    }

    /* 统一收尾：处理函数无论成功、拒绝还是不响应，请求JSON都只释放一次。 */
    cJSON_Delete(root);
    return result;
}
