#ifndef BUSINESS_ERROR_H
#define BUSINESS_ERROR_H

typedef enum {
    BUSINESS_OK = 0,
    BUSINESS_BUSY,
    BUSINESS_TIMEOUT,
    BUSINESS_INVALID_ARGUMENT,
    BUSINESS_INVALID_STATE,
    BUSINESS_NOT_SUPPORTED,
    BUSINESS_NOT_READY,
    BUSINESS_NOT_CONFIGURED,
    BUSINESS_EXECUTION_FAILED,
    BUSINESS_FLASH_ERROR,
    BUSINESS_POWER_OFF,
    BUSINESS_TX_FAILED,
    BUSINESS_SITE_DISABLED,
    BUSINESS_CANCELLED,
} business_error_t;

/* PC responses and console diagnostics share the same names. Success has no error name. */
const char *business_error_name(business_error_t error);

#endif
