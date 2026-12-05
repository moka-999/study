#include "business_error.h"
#include <stddef.h>

const char *business_error_name(business_error_t error)
{
    switch (error) {
    case BUSINESS_OK:
        return NULL;
    case BUSINESS_BUSY:
        return "busy";
    case BUSINESS_TIMEOUT:
        return "timeout";
    case BUSINESS_INVALID_ARGUMENT:
        return "invalidArgument";
    case BUSINESS_INVALID_STATE:
        return "invalidState";
    case BUSINESS_NOT_SUPPORTED:
        return "notSupported";
    case BUSINESS_NOT_READY:
        return "notReady";
    case BUSINESS_NOT_CONFIGURED:
        return "notConfigured";
    case BUSINESS_EXECUTION_FAILED:
        return "executionFailed";
    case BUSINESS_FLASH_ERROR:
        return "flashError";
    case BUSINESS_POWER_OFF:
        return "powerOff";
    case BUSINESS_TX_FAILED:
        return "txFailed";
    case BUSINESS_SITE_DISABLED:
        return "siteDisabled";
    case BUSINESS_CANCELLED:
        return "cancelled";
    }
    return "executionFailed";
}
