/* 验证实际 8890 处理函数；仅替换 W25、套接字写出、调度与时间。 */
#include "../App/tasks/pc/b1_maintenance.c"

static b1_ota_state_t journal;
static int healthy, confirms, sends, can_install, resetting;
static int factory_matches, factory_checks;
static TickType_t tick;
static uint16_t wire_command;
static char wire_json[520];
static uint8_t arena[32768] __attribute__((aligned(8)));
static size_t used;

static void output(const char *text)
{
    register uint32_t r0 __asm__("r0") = 4U;
    register const char *r1 __asm__("r1") = text;
    __asm__ volatile("bkpt 0xAB" : "+r"(r0), "+r"(r1) : : "memory");
}

static _Noreturn void exit_test(unsigned code)
{
    const unsigned block[] = {0x20026U, code};
    register uint32_t r0 __asm__("r0") = 0x20;
    register const unsigned *r1 __asm__("r1") = block;
    __asm__ volatile("bkpt 0xAB" : "+r"(r0), "+r"(r1) : : "memory");
    for (;;) {
    }
}

void test_abort(void)
{
    output("FAIL: maintenance exception\n");
    exit_test(1U);
}
#define EXPECT(expr)                                                                                         \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            output("FAIL: " #expr "\n");                                                                     \
            exit_test(1U);                                                                                   \
        }                                                                                                    \
    } while (0)
static void *allocate(size_t size)
{
    size_t rounded = (size + 7U) & ~(size_t)7U;
    if (rounded > sizeof(arena) - used) return NULL;
    void *result = arena + used;
    used += rounded;
    return result;
}
static void discard(void *ptr)
{
    (void)ptr;
}
int task_watchdog_services_ready(void)
{
    return healthy;
}
int log_console_reset_pending(void)
{
    return resetting;
}
void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}
TickType_t xTaskGetTickCount(void)
{
    return tick;
}
void vTaskDelay(TickType_t n)
{
    tick += n;
    b1_maintenance_decide(can_install);
}
uint32_t HAL_GetTick(void)
{
    return tick;
}
int network_config_get_boot_ip(uint8_t ip[4])
{
    memcpy(ip, "\xc0\xa8\x01\xcd", 4);
    return 0;
}
int flash_transaction_begin(uint32_t ms)
{
    (void)ms;
    return 0;
}
void flash_transaction_end(void) {}
int qspi_read_data(uint32_t a, uint8_t *b, uint32_t n)
{
    (void)a;
    (void)b;
    (void)n;
    return -1;
}
int qspi_ota_write(uint32_t a, const uint8_t *b, uint32_t n)
{
    (void)a;
    (void)b;
    (void)n;
    return -1;
}
int qspi_ota_erase(uint32_t a)
{
    (void)a;
    return -1;
}
int b1_ota_status(const ota_io_t *io, b1_ota_state_t *state)
{
    (void)io;
    *state = journal;
    return 0;
}
int b1_ota_confirm(const ota_io_t *io)
{
    (void)io;
    if (journal.phase != B1_OTA_TRIAL) return 0;
    ++confirms;
    journal.phase = B1_OTA_CONFIRMED;
    journal.stable = journal.candidate;
    memcpy(journal.stable_id, journal.candidate_id, 32);
    return 0;
}
int b1_ota_version(const ota_io_t *io, uint8_t slot, uint16_t v[3])
{
    (void)io;
    (void)slot;
    v[0] = 1;
    v[1] = 2;
    v[2] = 3;
    return 0;
}
int b1_ota_factory_identity(const uint8_t h[128], const uint8_t *app, uint8_t id[32], uint16_t version[3])
{
    EXPECT(h == (const uint8_t *)B1_OTA_FACTORY_HEADER && app == (const uint8_t *)B1_OTA_APP_BASE);
    ++factory_checks;
    if (!factory_matches) return -1;
    memset(id, 0xaa, 32);
    version[0] = 4;
    version[1] = 5;
    version[2] = 6;
    return 0;
}
uint32_t b1_ota_size(const uint8_t h[128])
{
    (void)h;
    return 1;
}
void b1_ota_id(const uint8_t h[128], uint8_t id[32])
{
    (void)h;
    memset(id, 0, 32);
}
int b1_ota_begin(const ota_io_t *io, const uint8_t h[128], uint8_t *slot)
{
    (void)io;
    (void)h;
    *slot = 1;
    return 0;
}
int b1_ota_write(const ota_io_t *io, uint8_t s, uint32_t off, const uint8_t *data, uint32_t n)
{
    (void)io;
    return s == 1 && off == 0 && n == 1 && *data == 0x61 ? 0 : -1;
}
int b1_ota_finish(const ota_io_t *io, uint8_t slot)
{
    (void)io;
    return slot == 1 ? 0 : -1;
}
ssize_t lwip_send(int fd, const void *data, size_t n, int flags)
{
    const uint8_t *b = data;
    EXPECT(fd == 12 && !flags && n > 18 && n - 18 < sizeof(wire_json));
    uint32_t length = ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3];
    const uint8_t version_flag_service[] = {0, 1, 0, 8, 0, 0};
    const uint8_t sequence_reserved[] = {0, 0, 0, 1, 0, 0};
    EXPECT(length == n && memcmp(b + 4, version_flag_service, sizeof(version_flag_service)) == 0);
    EXPECT(memcmp(b + 12, sequence_reserved, sizeof(sequence_reserved)) == 0);
    ++sends;
    wire_command = (uint16_t)((b[10] << 8) | b[11]);
    memcpy(wire_json, b + 18, n - 18);
    wire_json[n - 18] = 0;
    return n;
}

static void request(const char *json, uint16_t expected, const char *value)
{
    pc_protocol_frame_t f = {
        .command_id = 0x0901, .json = (const uint8_t *)json, .json_length = strlen(json)};
    EXPECT(respond(12, &f, 1U) == 0);
    EXPECT(wire_command == expected);
    EXPECT(strstr(wire_json, value) != NULL);
    if (expected == PC_COMMAND_COMMAND_RESP) {
        cJSON *body = cJSON_Parse(wire_json);
        EXPECT(body &&
               cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(body, "requestCommandId")) == f.command_id);
        EXPECT(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "status")), "failed") == 0);
        EXPECT(!cJSON_GetObjectItemCaseSensitive(body, "algorithmIndex"));
        cJSON_Delete(body);
    }
}

void test_main(void)
{
    pc_json_configure_allocator(allocate, discard);
    /* An SLT command on the maintenance port is an unsupported command without a schedule index. */
    pc_protocol_frame_t slt = {.command_id = PC_COMMAND_SLT_START, .json = (const uint8_t *)"{}", .json_length = 2U};
    EXPECT(respond(12, &slt, 1U) == 0 && wire_command == PC_COMMAND_COMMAND_RESP);
    cJSON *failure = cJSON_Parse(wire_json);
    EXPECT(failure &&
           cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(failure, "requestCommandId")) == slt.command_id);
    EXPECT(strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(failure, "errorCode")), "notSupported") == 0);
    EXPECT(!cJSON_GetObjectItemCaseSensitive(failure, "algorithmIndex"));
    cJSON_Delete(failure);
    sends = 0;
    const char *id = "0000000000000000000000000000000000000000000000000000000000000000";
    char payload[420], header[173];
    memset(header, 'A', 171);
    header[171] = '=';
    header[172] = 0;
    strcpy(s_transfer.uid, "AABBCC");
    tick = 17;
    journal.phase = B1_OTA_IDLE;
    journal.stable = journal.candidate = B1_OTA_NONE;
    EXPECT(!b1_maintenance_active());
    b1_maintenance_business_ready();
    healthy = 1;
    confirm_if_ready();
    EXPECT(tick == 17 && !confirms && !sends && b1_maintenance_watchdog_can_feed());
    request("{\"action\":\"query\"}", 0x0902, "\"activePackageId\":\"\"");
    EXPECT(strstr(wire_json, "\"runningVersion\":\"\"") && factory_checks == 1);
    s_factory.checked = 0;
    factory_matches = 1;
    request("{\"action\":\"query\"}", 0x0902, "\"activePackageId\":\"aaaaaaaa");
    request("{\"action\":\"query\"}", 0x0902, "\"runningVersion\":\"4.5.6\"");
    EXPECT(factory_checks == 2);
    sends = 0;

    /* 模拟升级后的第一次复位。尚无PC时本地就绪即可确认，而且业务门禁一直开放。 */
    s_can_feed = 0;
    healthy = 0;
    journal.phase = B1_OTA_TRIAL;
    journal.candidate = 1;
    tick = 24;
    confirm_if_ready();
    EXPECT(!confirms && !b1_maintenance_active());
    healthy = 1;
    confirm_if_ready();
    confirm_if_ready();
    EXPECT(tick == 24 && confirms == 1 && !sends && !b1_maintenance_active());
    request("{\"action\":\"query\"}", 0x0902, "\"state\":\"confirmed\"");
    snprintf(payload, sizeof(payload), "{\"action\":\"query\",\"packageId\":\"%s\"}", id);
    request(payload, 0x0903, "\"runningVersion\":\"1.2.3\"");
    request("{\"action\":\"query\",\"packageId\":\"other\"}", 0x0902, "\"state\":\"confirmed\"");
    snprintf(payload, sizeof(payload),
             "{\"action\":\"begin\",\"header\":\"%s\",\"uid\":\"AABBCC\",\"size\":129,\"packageId\":\"%s\"}",
             header, id);
    request(payload, 0x0006, "\"errorCode\":\"busy\"");
    EXPECT(!b1_maintenance_active());
    can_install = 1;
    resetting = 1;
    request(payload, 0x0006, "\"errorCode\":\"busy\"");
    EXPECT(!b1_maintenance_active());
    resetting = 0;
    request(payload, 0x0902, "\"nextOffset\":128");
    EXPECT(b1_maintenance_active());
    char begin_request[sizeof(payload)];
    strcpy(begin_request, payload);
    snprintf(payload, sizeof(payload), "{\"action\":\"cancel\",\"packageId\":\"%s\"}", id);
    request(payload, 0x0902, "\"state\":\"idle\"");
    EXPECT(!b1_maintenance_active());
    request(begin_request, 0x0902, "\"nextOffset\":128");
    snprintf(payload, sizeof(payload), "{\"action\":\"finish\",\"packageId\":\"%s\"}", id);
    request(payload, 0x0006, "\"errorCode\":\"incomplete\"");
    snprintf(payload, sizeof(payload),
             "{\"action\":\"write\",\"offset\":128,\"data\":\"YQ==\",\"packageId\":\"%s\"}", id);
    request(payload, 0x0902, "\"nextOffset\":129");
    request(payload, 0x0006, "\"errorCode\":\"invalidOffset\"");
    snprintf(payload, sizeof(payload), "{\"action\":\"finish\",\"packageId\":\"%s\"}", id);
    request(payload, 0x0902, "\"state\":\"pending\"");
    EXPECT(s_transfer.reboot && b1_maintenance_active());
    output("PASS: maintenance immediate health, silent boot, explicit result query and business admission\n");
    exit_test(0);
}
