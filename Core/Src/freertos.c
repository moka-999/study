#include "FreeRTOS.h"
#include "cmsis_os2.h"
#include "lwip.h"
#include "main.h"
#include "pc_protocol.h"
#include "result_led.h"
#include "task.h"
#include "queue.h"
#include "board_interfaces.h"
#include "uart_router.h"
#include "rk_link.h"
#include "app_tasks.h"
#include "monitor_task.h"
#include "config_save.h"
#include "pwr_ctrl.h"
#include "lwipopts.h"
#include "task_watchdog.h"
#include "board_watchdog_config.h"
#include "flash_bsp.h"
#include "log_console.h"
#include "net_console.h"
#include "b1_maintenance.h"
#include "board_diagnostics.h"
#include "board_identity.h"
#include "b2_service.h"
#include "b2_task.h"
#include <stdio.h>
#include "handoff_mcu.h"

/* 链接脚本为固定LwIP堆预留32KiB，其中需包含分配器元数据和对齐空间。 */
_Static_assert(MEM_SIZE <= 30U * 1024U, "Update B1 .lwip_heap reservation before growing MEM_SIZE");

/* RK串行执行，业务层通过完整请求/结果副本交换，不传递PC帧。 */
QueueHandle_t rkRequestQueue;
QueueHandle_t rkResponseQueue;

/*
 * 默认任务在线程上下文中初始化网络，随后处理串口、两个网络调试窗口和状态快照。
 * CMSIS 的 stack_size 以字节为单位。
 */
static const osThreadAttr_t s_default_task_attributes = {
    .name = "defaultTask",
    .stack_size = 12U * 1024U,
    .priority = osPriorityNormal,
};

static void StartDefaultTask(void *argument)
{
    (void)argument;
    /* 队列已在调度前注册；在调度后开启DMA，FromISR才有可用的内核上下文。 */
    uart_start_all();
    log_console_start();
    static const char handoff_banner[] = "[handoff] H1C same-IP/4M; full B1; OFF: net rk, then start rk\r\n";
    (void)log_console_write(handoff_banner, sizeof(handoff_banner) - 1U);
    static const char network_start[] = "[boot] lwIP init start\r\n";
    static const char network_done[] = "[boot] lwIP init returned; link requires status check\r\n";
    (void)log_console_write(network_start, sizeof(network_start) - 1U);
    MX_LWIP_Init();
    net_console_start();
    b1_maintenance_network_ready();
    (void)log_console_write(network_done, sizeof(network_done) - 1U);

    /* 初始化完成后，PG6在开站期间指示MCU就绪，与RK上电及测试结果无关。 */
    result_led_mcu_ready(B1_LED7_PORT, B1_LED7_PIN);
    printf("B1 slot code: %u (PB5..PB3)\r\n", (unsigned int)board_slot_code());

    for (;;) {
        /* 500ms 结果灯状态机必须非阻塞推进，后续网关任务才能并行运行。 */
        result_led_process(HAL_GetTick());
        monitor_power_process(HAL_GetTick());
        log_console_process();
        net_console_process();
        board_diagnostics_process();
        task_watchdog_progress(TASK_WATCHDOG_DEFAULT);
        osDelay(1U);
    }
}

#if BOARD_IWDG_ENABLE || defined(B1_MAINTENANCE)
/* IWDG由正式业务配置或Boot试运行启动；每500ms检查必要任务进展，超期停止喂狗。
 * OFF时也监督RK任务自身调度，不要求RK设备实际在线。 */
static void StartWatchdogTask(void *argument)
{
    (void)argument;
    for (;;) {
        if (task_watchdog_can_feed() && b1_maintenance_watchdog_can_feed()) IWDG1->KR = 0xAAAAU;
        vTaskDelay(pdMS_TO_TICKS(500U));
    }
}
#endif

void MX_FREERTOS_Init(void)
{
    /* cJSON全局分配器必须在任何任务创建前切换到AXI SRAM中的FreeRTOS堆。 */
    pc_json_configure_allocator(pvPortMalloc, vPortFree);
    config_save_prepare();
    if (flash_transaction_prepare() != 0) Error_Handler();
#if BOARD_IWDG_ENABLE || defined(B1_MAINTENANCE)
    task_watchdog_prepare(TASK_WATCHDOG_ALL);
#endif
    if (!b2_service_prepare() || !handoff_mcu_prepare()) Error_Handler();

    rkRequestQueue = xQueueCreate(8, sizeof(rk_request_t));
    rkResponseQueue = xQueueCreate(8, sizeof(rk_response_t));
    if (!rkRequestQueue || !rkResponseQueue || !monitor_task_prepare())
        Error_Handler();

    /* 三路独立接收队列；只有slot0进入RK协议，另外两路只交给本地日志模块。 */
    uart_register(UART_PORT_RK_PROTOCOL, &uart4_if);
    uart_register(UART_PORT_RK_DEBUG, &uart2_if);
    uart_register(UART_PORT_CONSOLE, &uart1_if);
    uart_rx_diagnostics_t uart_diagnostics;
    for (int port = 0; port < UART_PORT_COUNT; ++port) {
        if (!uart_get_rx_diagnostics(port, &uart_diagnostics)) Error_Handler();
    }

    if (osThreadNew(StartDefaultTask, NULL, &s_default_task_attributes) == NULL) {
        Error_Handler();
    }
    /* xTaskCreate 按 32 位字分配栈，TCP、RK、监测任务分别使用 24、32、4 KiB。 */
    if (xTaskCreate(StartTcpServerTask, "tcp", 6144, NULL, 5, NULL) != pdPASS ||
        xTaskCreate(StartRkTask, "rk", 8192, NULL, 3, NULL) != pdPASS ||
        xTaskCreate(StartMonitorTask, "monitor", 1024, NULL, 2, NULL) != pdPASS) {
        Error_Handler();
    }
    /* B2独立SPI任务使用4KiB栈，不进入RK的队列、流水号或结果处理。 */
    if (xTaskCreate(b1_maintenance_task, "maintenance", 3072U, NULL, 2U, NULL) != pdPASS) Error_Handler();
    if (xTaskCreate(StartB2Task, "b2", 1024, NULL, 4, NULL) != pdPASS) Error_Handler();
#if BOARD_IWDG_ENABLE || defined(B1_MAINTENANCE)
    if (xTaskCreate(StartWatchdogTask, "watchdog", 256, NULL, 25, NULL) != pdPASS)
        Error_Handler();
#endif
}

/* 栈溢出表示内存已可能损坏，立即停机，避免继续控制电源或发送错帧。 */
void vApplicationStackOverflowHook(TaskHandle_t task, char *task_name)
{
    (void)task;
    (void)task_name;
    taskDISABLE_INTERRUPTS();
    for (;;) {}
}
