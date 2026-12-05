#include "support/qemu_assert.h"
#include "task_watchdog.h"
#include "FreeRTOS.h"
#include "task.h"

static uint32_t tick;
uint32_t HAL_GetTick(void)
{
    return tick;
}
void vPortEnterCritical(void) {}
void vPortExitCritical(void) {}

void test_main(void)
{
    tick = UINT32_MAX - 1000U;
    task_watchdog_prepare(TASK_WATCHDOG_ALL);
    EXPECT(!task_watchdog_services_ready() && task_watchdog_can_feed());
    task_watchdog_progress(TASK_WATCHDOG_COUNT);
    for (unsigned i = 0; i < TASK_WATCHDOG_COUNT; ++i) task_watchdog_progress(i);
    EXPECT(task_watchdog_services_ready() && task_watchdog_can_feed());
    tick += 5000U;
    task_watchdog_progress(TASK_WATCHDOG_RK);
    EXPECT(task_watchdog_can_feed());
    ++tick;
    EXPECT(!task_watchdog_services_ready() && !task_watchdog_can_feed());
    for (unsigned i = 0; i < TASK_WATCHDOG_COUNT; ++i) task_watchdog_progress(i);
    EXPECT(!task_watchdog_services_ready() && !task_watchdog_can_feed());
    task_watchdog_prepare(1U << TASK_WATCHDOG_TCP);
    tick += 24999U;
    EXPECT(task_watchdog_can_feed() && !task_watchdog_services_ready());
    ++tick;
    EXPECT(!task_watchdog_can_feed());
    task_watchdog_prepare(0U);
    EXPECT(task_watchdog_services_ready() && task_watchdog_can_feed());
    task_watchdog_prepare(TASK_WATCHDOG_ALL + 1U);
    EXPECT(!task_watchdog_can_feed());
    test_message("PASS: task watchdog\n");
    test_exit(0);
}
