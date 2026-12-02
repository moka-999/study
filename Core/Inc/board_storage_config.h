#ifndef BOARD_STORAGE_CONFIG_H
#define BOARD_STORAGE_CONFIG_H

/* 0：未焊 W25，Boot 跳过器件、PC 使用下方常量；1：Boot 维护 FRU，App 仅读取 FRU。
 * 当前目标已焊 W25，默认 1；未装器件的目标须设为 0 并重编完整 Boot＋App。 */
#ifndef BOARD_W25_PRESENT
#define BOARD_W25_PRESENT 1
#endif
#if BOARD_W25_PRESENT != 0 && BOARD_W25_PRESENT != 1
#error "BOARD_W25_PRESENT只能为0或1"
#endif

#define TESTER_PRODUCT_NAME       "LPDDR4/X_200B"
#define TESTER_NAME               "JMCT-4000"
#define TESTER_HARDWARE_REVISION  "D00"
#define TESTER_BOARD_NAME         "RK3588_test"

/* 正式 App 仅写启动 IP 与电压补偿的专用记录。隔离自检使用末尾 64KiB。 */
#if defined(ENABLE_FLASH_SELF_TEST) && ENABLE_FLASH_SELF_TEST
#define APP_FLASH_WRITABLE 1
#else
#define APP_FLASH_WRITABLE 0
#endif
#endif
