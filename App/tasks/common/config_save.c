#include "config_save.h"
#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

typedef void (*save_fn_t)(void);
static StaticSemaphore_t s_lock_storage;
static SemaphoreHandle_t s_lock;
static TaskHandle_t s_worker;
static save_fn_t s_pending[2];
static unsigned s_count;

void config_save_prepare(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutexStatic(&s_lock_storage);
}

static void run_saves(void *argument)
{
    (void)argument;
    for (;;) {
        if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) continue;
        if (!s_count) {
            s_worker = NULL;
            xSemaphoreGive(s_lock);
            vTaskDelete(NULL);
            return;
        }
        save_fn_t save = s_pending[0];
        s_pending[0] = s_pending[1];
        --s_count;
        xSemaphoreGive(s_lock);
        save();
    }
}

int config_save_submit(void (*save)(void))
{
    if (!save || !s_lock) return 0;
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE) return 0;
    int accepted = 0;
    if (s_count < sizeof(s_pending) / sizeof(s_pending[0]) &&
        (s_worker || xTaskCreate(run_saves, "configSave", 768U, NULL, tskIDLE_PRIORITY + 1U, &s_worker) == pdPASS)) {
        s_pending[s_count++] = save;
        accepted = 1;
    }
    xSemaphoreGive(s_lock);
    return accepted;
}
