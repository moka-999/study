#ifndef B1_MONITOR_CONFIG_H
#define B1_MONITOR_CONFIG_H

#include "memory_monitor.h"

/* 只在监测任务启动时调用。wait_ms 必须至少等待指定毫秒。设备在上电后单独初始化。 */
void b1_monitor_configure(memory_monitor_t *monitor, void (*wait_ms)(uint32_t ms));

#endif
