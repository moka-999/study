#include "app_freertos.h"
#include "b1_board_init.h"
#include "board_diagnostics.h"
#include "board_power_config.h"
#include "cmsis_os2.h"
#include "main.h"
#include "pc_power_service.h"
#include "rk_execution.h"

/* RK原有任务接收CRC有效的普通心跳；本绑定不新建任务或增加线协议命令。 */
static const pc_power_rk_adapter_t s_power_rk = {
    .begin = rk_link_ready_begin,
    .poll = rk_link_ready_poll,
};

int main(void)
{
    b1_board_begin();
    board_diagnostics_boot_stage("power business config (OFF)");
    if (pc_power_service_configure(&b1_power_default_business, &s_power_rk) != 0)
        Error_Handler();
    b1_board_init_devices();
    board_diagnostics_boot_finish();
    osKernelInitialize();
    MX_FREERTOS_Init();
    osKernelStart();

    Error_Handler();
    return 0;
}

void Error_Handler(void)
{
    board_diagnostics_boot_error();
    __disable_irq();
    for (;;) {}
}
