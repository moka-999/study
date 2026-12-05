#include "rk_link.h"
#include "rk_trace.h"
#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include <string.h>
#if defined(B1_RK_UART)
#include "pwr_ctrl.h"
#endif

/* 编号命令目录：编号显式列出，不用数组下标+1推导协议值。
 * 入队检查、发送前复核、联调名称映射共用这一张表。增项前须确认RK实现；
 * 本表不替代正式PC业务的参数、电源、RK-ready和算法生命周期检查。
 */
static const rk_command_descriptor_t s_command_table[] = {
    { 0x81U, "gtest-stuck-address", RK_COMMAND_CATEGORY_FUNCTIONAL}, /* 粘滞地址测试。 */
    { 0x82U, "gtest-rand",          RK_COMMAND_CATEGORY_FUNCTIONAL}, /* 随机数测试。 */
    { 0x83U, "gtest-xor",           RK_COMMAND_CATEGORY_FUNCTIONAL}, /* 异或测试。 */
    { 0x84U, "gtest-sub",           RK_COMMAND_CATEGORY_FUNCTIONAL}, /* 减法测试。 */
    { 0x85U, "gtest-mul",           RK_COMMAND_CATEGORY_FUNCTIONAL}, /* 乘法测试。 */
    { 0x86U, "gtest-div",           RK_COMMAND_CATEGORY_FUNCTIONAL}, /* 除法测试。 */
    { 0x87U, "gtest-or",            RK_COMMAND_CATEGORY_FUNCTIONAL}, /* 按位或测试。 */
    { 0x88U, "gtest-and",           RK_COMMAND_CATEGORY_FUNCTIONAL}, /* 按位与测试。 */
    { 0x89U, "gtest-seqinc",        RK_COMMAND_CATEGORY_FUNCTIONAL}, /* 递增序列测试。 */
    { 0x8AU, "gtest-solidbits",     RK_COMMAND_CATEGORY_FUNCTIONAL}, /* 固定位模式测试。 */
    {0x8BU, "gtest-checkerboard",  RK_COMMAND_CATEGORY_FUNCTIONAL}, /* 棋盘格测试。 */
    {0x8CU, "gtest-blockseq",      RK_COMMAND_CATEGORY_FUNCTIONAL}, /* 块序列测试。 */
    {0x8DU, "gtest-walkbits0",     RK_COMMAND_CATEGORY_FUNCTIONAL}, /* 0位行走测试。 */
    {0x8EU, "gtest-walkbits1",     RK_COMMAND_CATEGORY_FUNCTIONAL}, /* 1位行走测试。 */
    {0x8FU, "gtest-bitspread",     RK_COMMAND_CATEGORY_FUNCTIONAL}, /* 位扩散测试。 */
    {0x90U, "gtest-bitflip",       RK_COMMAND_CATEGORY_FUNCTIONAL}, /* 位翻转测试。 */
    {0x91U, "mats",             RK_COMMAND_CATEGORY_FUNCTIONAL},   /* MATS测试 */
    {0x92U, "marchx",             RK_COMMAND_CATEGORY_FUNCTIONAL}, /* March X测试。 */
    {0x93U, "marchc-",            RK_COMMAND_CATEGORY_FUNCTIONAL}, /* March C-测试。 */
    {0x94U, "marchc+",            RK_COMMAND_CATEGORY_FUNCTIONAL}, /* March C+测试。 */
    /* IDD名称严格保留RK文档括号中的大小写；本表不宣称标准测量窗口已实现。 */
    {21U, "idd_0",              RK_COMMAND_CATEGORY_PARAMETRIC},
    {22U, "idd_2P",             RK_COMMAND_CATEGORY_PARAMETRIC},
    {23U, "idd_2PS",            RK_COMMAND_CATEGORY_PARAMETRIC},
    {24U, "idd_2N",             RK_COMMAND_CATEGORY_PARAMETRIC},
    {25U, "idd_2NS",            RK_COMMAND_CATEGORY_PARAMETRIC},
    {26U, "idd_3P",             RK_COMMAND_CATEGORY_PARAMETRIC},
    {27U, "idd_3PS",            RK_COMMAND_CATEGORY_PARAMETRIC},
    {28U, "idd_3N",             RK_COMMAND_CATEGORY_PARAMETRIC},
    {29U, "idd_3NS",            RK_COMMAND_CATEGORY_PARAMETRIC},
    {30U, "idd_4R",             RK_COMMAND_CATEGORY_PARAMETRIC},
    {31U, "idd_4W",             RK_COMMAND_CATEGORY_PARAMETRIC},
    {32U, "idd_5",              RK_COMMAND_CATEGORY_PARAMETRIC},
    {33U, "idd_5AB",            RK_COMMAND_CATEGORY_PARAMETRIC},
    {34U, "idd_5PB",            RK_COMMAND_CATEGORY_PARAMETRIC},
    {35U, "idd_6",              RK_COMMAND_CATEGORY_PARAMETRIC},
    {36U, "idd_6ET",            RK_COMMAND_CATEGORY_PARAMETRIC},
};

const rk_command_descriptor_t *rk_command_find_by_id(uint16_t command_id)
{
    for (unsigned i = 0U; i < sizeof(s_command_table) / sizeof(s_command_table[0]); ++i) {
        if (s_command_table[i].command_id == command_id) {
            return &s_command_table[i];
        }
    }
    return NULL;
}

const rk_command_descriptor_t *rk_command_find_by_name(const char *name)
{
    if (name == NULL) return NULL;
    for (unsigned i = 0U; i < sizeof(s_command_table) / sizeof(s_command_table[0]); ++i) {
        if (strcmp(s_command_table[i].name, name) == 0) {
            return &s_command_table[i];
        }
    }
    return NULL;
}

/* 命令和心跳共用的RK发送流水号；不允许外部直接修改。 */
static uint64_t s_next_sequence;
uint64_t rk_link_next_sequence(void)
{
    uint64_t sequence;
    taskENTER_CRITICAL();
    sequence = s_next_sequence++;
    taskEXIT_CRITICAL();
    return sequence;
}

/* TCP任务布防、RK任务更新；64位Seq及令牌须在同一临界区读写。
 * 上电前布防后，首个成功下发的心跳确定下界，拒绝旧启动/未来Seq；
 * RK定时发送可滞后、多帧同Seq，只要落在本轮窗口即有效。
 */
static struct {
    uint32_t token;
    uint64_t arm_sequence, first_tx, last_tx;
    uint8_t tx_seen, ready;
} s_ready;

int rk_link_ready_begin(uint32_t token)
{
    if (token == 0U) return -1;
    taskENTER_CRITICAL();
    memset(&s_ready, 0, sizeof(s_ready));
    s_ready.token = token;
    s_ready.arm_sequence = s_next_sequence;
    taskEXIT_CRITICAL();
    return 0;
}

int rk_link_ready_poll(uint32_t token)
{
    taskENTER_CRITICAL();
    int result = token != 0U && token == s_ready.token ? s_ready.ready : -1;
    taskEXIT_CRITICAL();
    return result;
}

void rk_link_ready_note_tx(uint64_t sequence)
{
    taskENTER_CRITICAL();
    /* 排除布防前已经分配Seq、但因UART锁/任务切换而较晚返回的旧发送。 */
    if (s_ready.token != 0U && !s_ready.ready &&
        (uint64_t)(sequence - s_ready.arm_sequence) <= INT64_MAX) {
        if (!s_ready.tx_seen) s_ready.first_tx = sequence;
        s_ready.last_tx = sequence;
        s_ready.tx_seen = 1U;
    }
    taskEXIT_CRITICAL();
}

/* 本次启动的频率快照。首次心跳与查询标志在同一临界区读取。 */
static struct {
    uint32_t token;
    int64_t value;
    int status;
} s_frequency;
static int64_t s_manual_frequency = -1;

void rk_link_manual_frequency(int64_t value)
{
    taskENTER_CRITICAL();
    s_manual_frequency = value;
    taskEXIT_CRITICAL();
}

void rk_link_ready_note_rx(const tlv_frame_t *frame)
{
    if (frame == NULL || !(frame->count == 0U ||
        (frame->count == 1U && frame->units[0].type == TLV_TYPE_HEARTBEAT &&
         frame->units[0].data_len == 0U))) return;
    taskENTER_CRITICAL();
    int first = !s_ready.ready && s_ready.token != 0U && s_ready.tx_seen &&
                rk_sequence_in_window(frame->sequence, s_ready.first_tx, s_ready.last_tx);
    int queried = s_frequency.token ? s_frequency.status != 0 : -1;
    s_manual_frequency = -1; /* SPL 已进入运行阶段，本次手动启动的频率到此为止。 */
    if (first) s_ready.ready = 1U;
    taskEXIT_CRITICAL();
    if (first) rk_trace_ready(frame->sequence, queried);
}

static QueueHandle_t rkRequestQueue;
static QueueHandle_t rkResponseQueue;

int rk_link_prepare(void)
{
    if (!rkRequestQueue) rkRequestQueue = xQueueCreate(8U, sizeof(rk_request_t));
    if (!rkResponseQueue) rkResponseQueue = xQueueCreate(8U, sizeof(rk_response_t));
    return rkRequestQueue && rkResponseQueue;
}

int rk_link_take_request(rk_request_t *request)
{
    return rkRequestQueue && rkResponseQueue && xQueueReceive(rkRequestQueue, request, 0U) == pdTRUE;
}

int rk_link_post_response(const rk_response_t *response)
{
    return rkResponseQueue && xQueueSend(rkResponseQueue, response, 0U) == pdTRUE;
}

int rk_link_queues_idle(void)
{
    return rkRequestQueue && rkResponseQueue && !uxQueueMessagesWaiting(rkRequestQueue) &&
           !uxQueueMessagesWaiting(rkResponseQueue);
}

int rk_link_request_valid(const rk_request_t *request)
{
    if (!request) return 0;
    if (rk_is_timing_command(request->command_id)) return request->timeout_ms == 0U;
    if (request->parameter_value != 0U || !rk_command_find_by_id(request->command_id)) return 0;
    uint64_t ticks = (uint64_t)request->timeout_ms * configTICK_RATE_HZ / 1000U;
    return request->timeout_ms == 0U || (ticks != 0U && ticks <= INT32_MAX);
}

int rk_link_request(const rk_request_t *request)
{
    if (!rkRequestQueue || !rkResponseQueue || !rk_link_request_valid(request)) return -1;
#if defined(B1_RK_UART)
    if (pwr_ctrl_get_state() != PWR_CTRL_STATE_ON) return -1;
#endif
    return xQueueSend(rkRequestQueue, request, 0U) == pdTRUE ? 0 : -2;
}
int rk_link_receive(rk_response_t *response)
{
    return response != NULL && rkResponseQueue != NULL &&
           xQueueReceive(rkResponseQueue, response, 0U) == pdTRUE;
}

void rk_link_frequency_begin(uint32_t token, int64_t value)
{
    if (!token) return;
    taskENTER_CRITICAL();
    s_frequency.token = token;
    s_frequency.value = value;
    s_frequency.status = 0;
    taskEXIT_CRITICAL();
}

int64_t rk_link_frequency_get(uint32_t *token)
{
    taskENTER_CRITICAL();
    int64_t value = s_frequency.token ? s_frequency.value : s_manual_frequency;
    if (token) *token = s_frequency.token;
    taskEXIT_CRITICAL();
    return value;
}

void rk_link_frequency_note_tx(uint32_t token, int success)
{
    taskENTER_CRITICAL();
    if (token && token == s_frequency.token) s_frequency.status = success ? 1 : -1;
    taskEXIT_CRITICAL();
}

int rk_link_frequency_status(uint32_t token)
{
    taskENTER_CRITICAL();
    int status = token && token == s_frequency.token ? s_frequency.status : -1;
    taskEXIT_CRITICAL();
    return status;
}

void rk_link_frequency_end(uint32_t token)
{
    taskENTER_CRITICAL();
    if (token && token == s_frequency.token) memset(&s_frequency, 0, sizeof(s_frequency));
    taskEXIT_CRITICAL();
}
