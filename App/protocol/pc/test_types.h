#ifndef TEST_TYPES_H
#define TEST_TYPES_H

#include <stdint.h>

/* 当前B1有两个LPDDR镜像，各只有dut[0]；ID只用于核对收件板，不修改B2配置。 */
#define PC_SITE_MIRROR_COUNT 2U
typedef struct {
    uint16_t tester_id, site_id;
    uint8_t enabled;
    uint8_t mirror_mask; /* 位0/1表示对应镜像的dut[0]可显示。 */
} pc_site_config_t;

#define PC_TIMING_PARAMETER_COUNT 15U
/* PC负责参数单位、器件适用性及安全范围；MCU只检查十进制整数能否无损编码。
 * present按下方命令映射的序号置位；空串/缺省不置位，frequency缺省为-1。
 */
typedef struct {
    int64_t frequency;
    uint32_t values[PC_TIMING_PARAMETER_COUNT];
    uint16_t present;
} pc_timing_parameters_t;
/* 0..14映射0x25、0x26、0x28..0x34；越界返回0，不使用未实现的0x27。 */
uint16_t pc_timing_command(unsigned index);
/* 一颗DDR的FUNC结论；数组位置0/1对应mirrorIndex，不含共用板卡信息与测量值。 */
#define PC_FUNCTIONAL_DIE_COUNT 2U
typedef struct {
    uint64_t error_address; /* 失败时原样输出16位十六进制地址，包括0；通过时输出null。 */
    const char *error_type; /* 借用非NULL字符串；RK未提供类型时为空，不能根据地址猜类型。 */
    uint8_t failed;         /* 0=PASS、1=FAIL；组包转换为PC testStatus的1/0。 */
} pc_functional_die_result_t;

#endif
