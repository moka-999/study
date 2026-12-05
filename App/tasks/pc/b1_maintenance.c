/* 8890 收包、写 W25 和答复全部在维护任务；8888 不产生任何维护响应。 */
#include "b1_maintenance.h"
#include "b1_ota.h"
#include "board_network_config.h"
#include "board_identity.h"
#include "board_storage_config.h"
#include "flash_bsp.h"
#include "qspi_hw.h"
#include "pc_command.h"
#include "pc_command_response.h"
#include "pc_protocol.h"
#include "pc_state_machine.h"
#include "network_config.h"
#include "log_console.h"
#include "task_watchdog.h"
#include "main.h"
#include "FreeRTOS.h"
#include "task.h"
#include "lwip/sockets.h"
#include "lwip/errno.h"
#include "cJSON.h"
#include <stdio.h>
#include <string.h>

#define CHUNK_BYTES 2048U
#define SESSION_TIMEOUT_MS 10000U

static const ota_io_t s_io = {qspi_read_data, qspi_ota_write, qspi_ota_erase};
static volatile enum { FREE, REQUESTED, ACCEPTED, DENIED } s_gate;
static volatile int s_network_ready, s_business_ready, s_can_feed;
static struct {
    char uid[25], package_id[65];
    uint32_t offset, length;
    TickType_t last_write;
    uint8_t slot, reboot;
} s_transfer;

/* SWD 首装时 W25 还没有稳定槽。仅维护端口按需验证出厂清单和内部 App，
 * 同一次启动内镜像不会被 App 自行修改，因此成功与失败都可以缓存。 */
static struct {
    int checked, valid;
    uint8_t id[32];
    uint16_t version[3];
} s_factory;

int b1_maintenance_active(void)
{
    return s_gate == ACCEPTED;
}
int b1_maintenance_admission_requested(void)
{
    return s_gate == REQUESTED;
}

void b1_maintenance_decide(int idle)
{
    taskENTER_CRITICAL();
    if (s_gate == REQUESTED) s_gate = idle && !log_console_reset_pending() ? ACCEPTED : DENIED;
    taskEXIT_CRITICAL();
}

void b1_maintenance_network_ready(void)
{
    s_network_ready = 1;
}
void b1_maintenance_business_ready(void)
{
    s_business_ready = 1;
}
int b1_maintenance_watchdog_can_feed(void)
{
    return !BOARD_W25_PRESENT || s_can_feed;
}

static void release_transfer(void)
{
    s_transfer.package_id[0] = 0;
    s_transfer.offset = s_transfer.length = 0U;
    s_gate = FREE;
}

static int reserve_board(void)
{
    TickType_t start = xTaskGetTickCount();
    s_gate = REQUESTED;
    while (s_gate == REQUESTED && xTaskGetTickCount() - start < pdMS_TO_TICKS(1000U))
        vTaskDelay(pdMS_TO_TICKS(5U));
    taskENTER_CRITICAL();
    int granted = s_gate == ACCEPTED;
    if (!granted) s_gate = FREE;
    taskEXIT_CRITICAL();
    return granted;
}

/* 在已确认网络初始化、业务 socket 可监听、四个任务都实际推进后处理试运行。
 * 原固件的测试从启动就可使用；门禁只用于接收安装包，不涵盖确认流程。 */
static void confirm_if_ready(void)
{
    if (s_can_feed || !s_business_ready || !task_watchdog_services_ready()) return;
    if (flash_transaction_begin(100U) != 0) return;
    b1_ota_state_t state;
    if (b1_ota_status(&s_io, &state) == 0 && (state.phase != B1_OTA_TRIAL || b1_ota_confirm(&s_io) == 0))
        s_can_feed = 1;
    flash_transaction_end();
}

static void hex_id(const uint8_t bytes[32], char out[65])
{
    static const char hex[] = "0123456789abcdef";
    for (unsigned i = 0; i < 32U; ++i) {
        out[2U * i] = hex[bytes[i] >> 4];
        out[2U * i + 1U] = hex[bytes[i] & 15];
    }
    out[64] = 0;
}

static const char *str_field(const cJSON *root, const char *key)
{
    const char *s = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, key));
    return s ? s : "";
}

static int u32_field(const cJSON *root, const char *key, uint32_t *out)
{
    const cJSON *n = cJSON_GetObjectItemCaseSensitive(root, key);
    if (!cJSON_IsNumber(n) || n->valuedouble < 0 || n->valuedouble > UINT32_MAX) return 0;
    *out = (uint32_t)n->valuedouble;
    return n->valuedouble == *out;
}

/* 有界 Base64 解码，拒绝非法 padding、尾随内容和超长分块。 */
static uint32_t decode64(const char *s, uint8_t *out, size_t cap)
{
    static const char chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t len = strlen(s), pos = 0;
    if (!len || len % 4U || len > 4U * ((cap + 2U) / 3U)) return 0;
    for (size_t i = 0; i < len; i += 4U) {
        unsigned bits = 0, pad = 0;
        for (unsigned j = 0; j < 4U; ++j) {
            char c = s[i + j];
            bits <<= 6;
            if (c == '=' && j >= 2U && i + 4U == len) {
                ++pad;
                continue;
            }
            const char *p = strchr(chars, c);
            if (!p || pad) return 0;
            bits |= (unsigned)(p - chars);
        }
        unsigned count = 3U - pad;
        if (pos + count > cap || (pad && (bits & ((1U << (8U * pad)) - 1U)))) return 0;
        out[pos++] = (uint8_t)(bits >> 16);
        if (count >= 2U) out[pos++] = (uint8_t)(bits >> 8);
        if (count == 3U) out[pos++] = (uint8_t)bits;
    }
    return (uint32_t)pos;
}

static int query(const char *wanted, char *json, size_t capacity, uint16_t *cmd)
{
    static const char *const names[] = {"idle", "pending", "trial", "confirmed", "rolledBack", "restoring"};
    b1_ota_state_t state;
    uint8_t ip[4];
    network_config_get_boot_ip(ip);
    char selected[65] = "", active[65] = "", version[24] = "";
    if (flash_transaction_begin(1000U) != 0) return -1;
    int rc = b1_ota_status(&s_io, &state);
    uint8_t current = B1_OTA_NONE;
    uint16_t v[3];
    if (!rc && state.phase < sizeof(names) / sizeof(names[0])) {
        if (state.candidate < B1_OTA_NONE) hex_id(state.candidate_id, selected);
        current = state.phase == B1_OTA_TRIAL ? state.candidate : state.stable;
        if (current < B1_OTA_NONE) {
            hex_id(state.phase == B1_OTA_TRIAL ? state.candidate_id : state.stable_id, active);
            if (b1_ota_version(&s_io, current, v) == 0)
                snprintf(version, sizeof(version), "%u.%u.%u", v[0], v[1], v[2]);
        }
    } else
        rc = -1;
    flash_transaction_end();
    if (rc) return -1;
    if (current == B1_OTA_NONE && state.phase != B1_OTA_TRIAL) {
        if (!s_factory.checked) {
            s_factory.valid = b1_ota_factory_identity((const uint8_t *)B1_OTA_FACTORY_HEADER,
                                                      (const uint8_t *)B1_OTA_APP_BASE, s_factory.id,
                                                      s_factory.version) == 0;
            s_factory.checked = 1;
        }
        if (s_factory.valid) {
            hex_id(s_factory.id, active);
            snprintf(version, sizeof(version), "%u.%u.%u", s_factory.version[0], s_factory.version[1],
                     s_factory.version[2]);
        }
    }
    if (state.phase == B1_OTA_CONFIRMED) snprintf(selected, sizeof(selected), "%s", active);
    const char *status = names[state.phase];
    if (b1_maintenance_active() && !s_transfer.reboot) {
        status = "uploading";
        snprintf(selected, sizeof(selected), "%s", s_transfer.package_id);
    } else if (*wanted && !strcmp(wanted, selected) &&
               (state.phase == B1_OTA_CONFIRMED || state.phase == B1_OTA_ROLLED_BACK))
        *cmd = PC_COMMAND_FIRMWARE_UPGRADE_COMPLETE;
    snprintf(json, capacity,
             "{\"status\":\"ok\",\"uid\":\"%s\",\"bootIp\":\"%u.%u.%u.%u\","
             "\"state\":\"%s\",\"packageId\":\"%s\",\"activePackageId\":\"%s\",\"runningVersion\":\"%s\","
             "\"nextOffset\":%lu,\"uptimeMs\":%lu}",
             s_transfer.uid, ip[0], ip[1], ip[2], ip[3], status, selected, active, version,
             (unsigned long)s_transfer.offset, (unsigned long)HAL_GetTick());
    return 0;
}

static const char *begin(const cJSON *root, const char *id)
{
    uint8_t header[B1_OTA_HEADER_BYTES], digest[32];
    uint32_t total;
    char calculated[65];
    if (strcmp(str_field(root, "uid"), s_transfer.uid)) return "wrongDevice";
    if (!u32_field(root, "size", &total) || total <= sizeof(header) ||
        total > B1_OTA_MAX_BYTES + sizeof(header) ||
        decode64(str_field(root, "header"), header, sizeof(header)) != sizeof(header) ||
        b1_ota_size(header) != total - sizeof(header))
        return "invalidArgument";
    b1_ota_id(header, digest);
    hex_id(digest, calculated);
    if (strcmp(id, calculated)) return "invalidArgument";
    if (b1_maintenance_active() || !reserve_board()) return "busy";
    int rc = -1;
    if (flash_transaction_begin(1000U) == 0) {
        rc = b1_ota_begin(&s_io, header, &s_transfer.slot);
        flash_transaction_end();
    }
    if (rc) {
        release_transfer();
        return "packageRejected";
    }
    memcpy(s_transfer.package_id, calculated, sizeof(calculated));
    s_transfer.offset = sizeof(header);
    s_transfer.length = total;
    s_transfer.last_write = xTaskGetTickCount();
    return NULL;
}

static const char *transfer(const cJSON *root, uint16_t *cmd, char *json, size_t capacity)
{
    static uint8_t chunk[CHUNK_BYTES]; /* 由唯一维护任务顺序复用。 */
    const char *action = str_field(root, "action"), *id = str_field(root, "packageId");
    if (!strcmp(action, "query")) return query(id, json, capacity, cmd) == 0 ? NULL : "storageError";
    if (!strcmp(action, "begin")) {
        const char *error = begin(root, id);
        if (error) return error;
    } else {
        if (!b1_maintenance_active() || !*id || strcmp(id, s_transfer.package_id)) return "invalidState";
        if (!strcmp(action, "cancel"))
            release_transfer();
        else if (!strcmp(action, "write")) {
            uint32_t offset, n = decode64(str_field(root, "data"), chunk, sizeof(chunk));
            if (!u32_field(root, "offset", &offset) || offset != s_transfer.offset || !n ||
                n > s_transfer.length - offset)
                return "invalidOffset";
            if (flash_transaction_begin(1000U) != 0) return "storageError";
            int rc = b1_ota_write(&s_io, s_transfer.slot, offset - B1_OTA_HEADER_BYTES, chunk, n);
            flash_transaction_end();
            if (rc) {
                release_transfer();
                return "storageError";
            }
            s_transfer.offset += n;
            s_transfer.last_write = xTaskGetTickCount();
        } else if (!strcmp(action, "finish")) {
            if (s_transfer.offset != s_transfer.length) return "incomplete";
            if (flash_transaction_begin(1000U) != 0) return "storageError";
            int rc = b1_ota_finish(&s_io, s_transfer.slot);
            flash_transaction_end();
            if (rc) {
                release_transfer();
                return "packageRejected";
            }
            s_transfer.reboot = 1;
        } else
            return "notSupported";
    }
    snprintf(json, capacity, "{\"status\":\"ok\",\"state\":\"%s\",\"nextOffset\":%lu}",
             s_transfer.reboot         ? "pending"
             : b1_maintenance_active() ? "uploading"
                                       : "idle",
             (unsigned long)s_transfer.offset);
    return NULL;
}

static int respond(int fd, const pc_protocol_frame_t *frame, uint32_t seq)
{
    char json[512];
    uint8_t wire[sizeof(json) + PC_PROTOCOL_HEADER_SIZE];
    uint32_t size;
    uint16_t command = PC_COMMAND_FIRMWARE_UPGRADE_RESP;
    cJSON *root = NULL;
    const char *error;
    if (frame->command_id != PC_COMMAND_FIRMWARE_UPGRADE_REQUEST)
        error = "notSupported";
    else if (pc_json_parse_object(frame->json, frame->json_length, &root, NULL) != PC_JSON_OK)
        error = "invalidArgument";
    else
        error = transfer(root, &command, json, sizeof(json));
    cJSON_Delete(root);
    if (error) {
        const pc_command_result_t failure = {
            .request_command = frame->command_id, .status = "failed", .error = error
        };
        if (pc_command_response_build(&failure, seq, wire, sizeof(wire), &size)) return -1;
    } else if (pc_protocol_build_response(command, seq, (const uint8_t *)json, strlen(json),
                                          wire, sizeof(wire), &size)) {
        return -1;
    }
    uint32_t off = 0;
    while (off < size) {
        int n = send(fd, wire + off, size - off, 0);
        if (n <= 0) return -1;
        off += (uint32_t)n;
    }
    return 0;
}

/* 断线或超过一帧的总等待时间就释放上传门禁；登录查询不会锁住任何业务。 */
static void serve(int fd)
{
    static pc_sm_t sm;
    uint8_t buf[512];
    uint32_t seq = 1;
    TickType_t start = xTaskGetTickCount();
    struct timeval timeout = {0, 100000};
    struct timeval send_timeout = {1, 0};
    struct linger bounded_close = {1, 1};
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &send_timeout, sizeof(send_timeout)) ||
        setsockopt(fd, SOL_SOCKET, SO_LINGER, &bounded_close, sizeof(bounded_close)))
        return;
    pc_sm_init(&sm);
    while (xTaskGetTickCount() - start < pdMS_TO_TICKS(SESSION_TIMEOUT_MS)) {
        /* 仅查询或重复错误分块不能无限占用安装门禁。 */
        if (b1_maintenance_active() &&
            xTaskGetTickCount() - s_transfer.last_write >= pdMS_TO_TICKS(SESSION_TIMEOUT_MS))
            break;
        confirm_if_ready();
        int n = recv(fd, buf, sizeof(buf), 0);
        if (n == 0) break;
        if (n < 0 && (errno == EWOULDBLOCK || errno == EAGAIN)) continue;
        if (n < 0) break;
        for (int i = 0; i < n; ++i) {
            pc_sm_feed_result_t r = pc_sm_feed(&sm, buf[i]);
            if (r == PC_SM_FEED_ERROR) return;
            if (r != PC_SM_FEED_FRAME_READY) continue;
            pc_protocol_frame_t frame;
            if (pc_sm_get_frame(&sm, &frame) || respond(fd, &frame, seq++) || s_transfer.reboot) return;
            pc_sm_reset(&sm);
            start = xTaskGetTickCount();
        }
    }
}

void b1_maintenance_task(void *argument)
{
    (void)argument;
    while (!s_network_ready)
        vTaskDelay(pdMS_TO_TICKS(10U));
    if (!BOARD_W25_PRESENT) {
        vTaskDelete(NULL);
        return;
    }
    board_uid_text(s_transfer.uid);
    for (;;) {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) {
            vTaskDelay(pdMS_TO_TICKS(100U));
            continue;
        }
        int one = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        struct sockaddr_in addr = {0};
        addr.sin_len = sizeof(addr);
        addr.sin_family = AF_INET;
        addr.sin_port = htons(B1_MAINT_TCP_PORT);
        addr.sin_addr.s_addr = INADDR_ANY;
        if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0 && listen(fd, 1) == 0) {
            for (;;) {
                confirm_if_ready();
                fd_set readset;
                FD_ZERO(&readset);
                FD_SET(fd, &readset);
                struct timeval tv = {0, 100000};
                int ready = select(fd + 1, &readset, NULL, NULL, &tv);
                if (ready < 0) break;
                if (!ready) continue;
                int client = accept(fd, NULL, NULL);
                if (client < 0) break;
                /* 查询后工具会立即新建连接上传；保留监听，待接连接最多一条。 */
                serve(client);
                if (!s_transfer.reboot) release_transfer();
                close(client);
                if (s_transfer.reboot) {
                    vTaskDelay(pdMS_TO_TICKS(150U));
                    NVIC_SystemReset();
                }
            }
        }
        close(fd);
        vTaskDelay(pdMS_TO_TICKS(20U));
    }
}
