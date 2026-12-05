/* 生产驱动、Flash 事务和保存队列；只替换 SPI、QSPI、时钟和调度器。 */
#include "ad7124.h"
#include "config_save.h"
#include "flash_bsp.h"
#include "qspi_hw.h"
#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "support/qemu_assert.h"

static int selected, transfers, waits, spi_error;
static void select_adc(int active)
{
    EXPECT(selected != active);
    selected = active;
}
static void wait_ms(uint32_t ms)
{
    EXPECT(!selected && ms == 1U);
    ++waits;
}
static int transfer(spi_if_t *bus, uint8_t *tx, uint8_t *rx, uint16_t len)
{
    (void)bus;
    EXPECT(selected && tx[0] == (0x40 | AD7124_REG_ID) && len == 2);
    rx[1] = AD7124_ID_AD7124_4_REV_E;
    ++transfers;
    return spi_error;
}
static int send_data(spi_if_t *bus, uint8_t *tx, uint16_t len)
{
    (void)bus;
    EXPECT(selected && len == 2 && tx[0] == AD7124_REG_DATA && tx[1] == 0x55);
    ++transfers;
    return spi_error;
}
static void test_adc(void)
{
    spi_if_t spi = {.transfer = transfer, .send = send_data};
    ad7124_t adc = {.spi = &spi, .select = select_adc, .wait_ms = wait_ms};
    uint8_t data = 0x55;
    EXPECT(ad7124_read_id(&adc) == IF_OK);
    EXPECT(adc.id == AD7124_ID_AD7124_4_REV_E);
    EXPECT(ad7124_write_reg(&adc, AD7124_REG_DATA, &data, 1) == IF_OK);
    spi_error = IF_TIMEOUT;
    EXPECT(ad7124_read_reg(&adc, AD7124_REG_ID, &data, 1) == IF_ERR && data == 0x55);
    EXPECT(ad7124_write_reg(&adc, AD7124_REG_DATA, &data, 1) == IF_TIMEOUT);
    EXPECT(waits == 4 && transfers == 4 && !selected);
    EXPECT(ad7124_init(&adc) == IF_ERR); /* no channel configuration */
    adc.select = NULL;
    EXPECT(ad7124_read_id(&adc) == IF_ERR);
    adc.select = select_adc;
    adc.wait_ms = NULL;
    EXPECT(ad7124_reset(&adc) == IF_ERR);
    EXPECT(waits == 4 && transfers == 4 && !selected);
}

static int init_calls, init_error = IF_ERR, busy_calls, busy_error;
int qspi_init(void)
{
    ++init_calls;
    return init_error;
}
int qspi_wait_busy(uint32_t ms)
{
    EXPECT(ms == 10);
    ++busy_calls;
    return busy_error;
}
int qspi_read_data(uint32_t address, uint8_t *buf, uint32_t len)
{
    (void)address;
    (void)buf;
    (void)len;
    return IF_ERR;
}

static int flash_lock, config_lock;
QueueHandle_t xQueueCreateMutex(uint8_t type)
{
    (void)type;
    return (QueueHandle_t)&flash_lock;
}
QueueHandle_t xQueueCreateMutexStatic(uint8_t type, StaticQueue_t *buffer)
{
    (void)type;
    EXPECT(buffer);
    return (QueueHandle_t)&config_lock;
}
BaseType_t xQueueSemaphoreTake(QueueHandle_t queue, TickType_t ticks)
{
    (void)ticks;
    int *lock = (int *)queue;
    if (*lock) return pdFALSE;
    *lock = 1;
    return pdTRUE;
}
BaseType_t xQueueGenericSend(QueueHandle_t queue, const void *item, TickType_t ticks, BaseType_t position)
{
    (void)item;
    (void)ticks;
    (void)position;
    int *lock = (int *)queue;
    EXPECT(*lock);
    *lock = 0;
    return pdTRUE;
}

static void test_flash(void)
{
    EXPECT(flash_transaction_prepare() == 0);
    EXPECT(flash_transaction_begin(10) != 0 && init_calls == 0);
    EXPECT(flash_if.init(&flash_if) == IF_ERR);
    EXPECT(flash_transaction_begin(10) != 0 && !flash_lock && !busy_calls);
    init_error = IF_OK;
    EXPECT(flash_if.init(&flash_if) == IF_OK);
    EXPECT(flash_if.init(&flash_if) == IF_OK && init_calls == 2);
    EXPECT(flash_transaction_begin(10) == 0 && flash_lock && busy_calls == 1);
    EXPECT(flash_transaction_begin(10) != 0 && busy_calls == 1);
    flash_transaction_end();
    busy_error = IF_TIMEOUT;
    EXPECT(flash_transaction_begin(10) != 0 && !flash_lock);
    busy_error = IF_OK;
    EXPECT(flash_transaction_begin(10) == 0 && flash_lock && init_calls == 2);
    flash_transaction_end();
}

static TaskFunction_t worker;
static int no_memory, created, deleted, saved;
BaseType_t xTaskCreate(TaskFunction_t entry, const char *name, configSTACK_DEPTH_TYPE depth, void *arg,
                       UBaseType_t priority, TaskHandle_t *handle)
{
    (void)name;
    (void)arg;
    EXPECT(config_lock && depth == 768 && priority == tskIDLE_PRIORITY + 1);
    if (no_memory) return errCOULD_NOT_ALLOCATE_REQUIRED_MEMORY;
    ++created;
    worker = entry;
    *handle = (TaskHandle_t)&worker;
    return pdPASS;
}
void vTaskDelete(TaskHandle_t task)
{
    EXPECT(!task && !config_lock);
    ++deleted;
}
static void job_one(void)
{
    EXPECT(!config_lock);
    saved = saved * 10 + 1;
}
static void job_two(void)
{
    EXPECT(!config_lock);
    saved = saved * 10 + 2;
}
static void test_saves(void)
{
    EXPECT(!config_save_submit(job_one));
    config_save_prepare();
    no_memory = 1;
    EXPECT(!config_save_submit(job_two));
    no_memory = 0;
    EXPECT(config_save_submit(job_one) && config_save_submit(job_two));
    EXPECT(!config_save_submit(job_one) && created == 1 && saved == 0);
    worker(NULL);
    EXPECT(saved == 12 && deleted == 1);
    EXPECT(config_save_submit(job_two) && created == 2);
    worker(NULL);
    EXPECT(saved == 122 && deleted == 2);
}

void test_main(void)
{
    test_adc();
    test_flash();
    test_saves();
    test_message("PASS: device ports, W25 initialization, busy handling and queued saves\n");
    test_exit(0);
}
