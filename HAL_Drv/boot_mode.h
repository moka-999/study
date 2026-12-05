#ifndef BOOT_MODE_H
#define BOOT_MODE_H

typedef enum {
    BOOT_MODE_USB_MASKROM = 0,
    BOOT_MODE_SD_CARD,
    BOOT_MODE_EMMC,
    BOOT_MODE_FSPI_M0,
    BOOT_MODE_FSPI_M1,
    BOOT_MODE_FSPI_M2,
    BOOT_MODE_EMMC_SD,
    BOOT_MODE_COUNT,
} boot_mode_t;

#endif
