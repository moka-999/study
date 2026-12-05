#ifndef B1_QEMU_ASSERT_H
#define B1_QEMU_ASSERT_H

#include <stdint.h>

static void test_message(const char *text)
{
    register unsigned op __asm__("r0") = 4U;
    register const char *arg __asm__("r1") = text;
    __asm__ volatile("bkpt 0xab" : "+r"(op), "+r"(arg) : : "memory");
}

static _Noreturn void test_exit(unsigned code)
{
    const uint32_t result[] = {0x20026U, code};
    register unsigned op __asm__("r0") = 0x20U;
    register const void *arg __asm__("r1") = result;
    __asm__ volatile("bkpt 0xab" : "+r"(op), "+r"(arg) : : "memory");
    for (;;) {
    }
}

#define EXPECT(expr)                                                                                                   \
    do {                                                                                                               \
        if (!(expr)) {                                                                                                 \
            test_message("FAIL " #expr "\n");                                                                          \
            test_exit(1);                                                                                              \
        }                                                                                                              \
    } while (0)
void test_abort(void)
{
    test_message("FAIL CPU exception\n");
    test_exit(1);
}

#endif
