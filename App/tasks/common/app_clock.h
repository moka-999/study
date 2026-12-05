#ifndef APP_CLOCK_H
#define APP_CLOCK_H
#include <stdint.h>

/* 单调毫秒计数，按 uint32_t 回绕。 */
uint32_t app_now_ms(void);

#endif
