/* 本板监测器件、GPIO片选和模拟基准的唯一绑定入口，仅复制配置。 */
#include "b1_monitor_config.h"
#include "board_interfaces.h"
#include "board_adc_config.h"
#include <string.h>

void b1_monitor_configure(memory_monitor_t *monitor, void (*wait_ms)(uint32_t ms))
{
    if (!monitor) return;
    memset(monitor, 0, sizeof(*monitor));
    monitor->pac.bus = &i2c4_if;
    monitor->pac.addr = PAC1934_ADDR_B1;
    monitor->pac.rsense_uohm = PAC1934_RSENSE_B1_UOHM;
    monitor->pac.wait_ms = wait_ms;
    monitor->adc.spi = &spi4_if;
    static const ad7124_input_t inputs[AD7124_SCAN_CHANNELS] = {
        {AD7124_AIN_AIN0, AD7124_AIN_AIN1},
        {AD7124_AIN_AIN2, AD7124_AIN_AIN3},
        {AD7124_AIN_AIN4, AD7124_AIN_AIN5},
    };
    monitor->adc.inputs = inputs;
    monitor->adc.select = b1_adc_select;
    monitor->adc.wait_ms = wait_ms;
    /* B1负端AIN1/3/5接AGND，启用接地输入的诊断策略。 */
    monitor->adc.grounded_ainm = 1U;
    monitor->reference_mv = BOARD_AD_REFERENCE_MV;
    monitor->adc.use_avdd_reference = BOARD_AD_USE_AVDD_REFERENCE;
}
