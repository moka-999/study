/* Compare public read contracts using the same scripted SPI responses for both revisions. */
#include "ad7124.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint8_t reg;
    uint32_t response;
    unsigned repeat;
    int result;
} read_t;

static read_t reads[130];
static unsigned count, next_read, waits, transfers;
static int selected;
static spi_if_t bus;
static ad7124_t adc;
static int32_t output[16];
static uint8_t channel, got;

static void select_adc(int active)
{
    assert(selected != active);
    selected = active;
    printf(" %c", active ? '<' : '>');
}
static void wait_ms(uint32_t ms)
{
    assert(!selected && ms == 1U);
    ++waits;
    printf(" W%lu", (unsigned long)ms);
}
#ifdef REFERENCE_ADC_GPIO
static GPIO_TypeDef port;
void HAL_GPIO_WritePin(GPIO_TypeDef *gpio, uint16_t pin, GPIO_PinState state)
{
    assert(gpio == &port && pin == 7U);
    select_adc(state == GPIO_PIN_RESET);
}
void HAL_Delay(uint32_t ms)
{
    wait_ms(ms);
}
#endif

static int transfer(spi_if_t *spi, uint8_t *tx, uint8_t *rx, uint16_t length)
{
    assert(spi == &bus && selected && next_read < count);
    read_t *r = &reads[next_read];
    assert(tx[0] == (0x40U | r->reg));
    assert(length == (r->reg == AD7124_REG_STATUS ? 2 : r->reg == AD7124_REG_DATA ? 5 : 4));
    printf(" R%02x", (unsigned)tx[0]);
    for (unsigned i = 1; i < length; ++i) {
        assert(tx[i] == 0);
        rx[i] = (uint8_t)(r->response >> (8U * (length - 1U - i)));
        printf("%02x", (unsigned)rx[i]);
    }
    ++transfers;
    if (!--r->repeat) ++next_read;
    return r->result;
}
static void expect_read(uint8_t reg, uint32_t response, unsigned repeat, int result)
{
    assert(count < sizeof reads / sizeof reads[0]);
    reads[count++] = (read_t){reg, response, repeat, result};
}
static void conversion(uint32_t raw, uint8_t status)
{
    expect_read(AD7124_REG_STATUS, 0, 1, IF_OK);
    expect_read(AD7124_REG_DATA, (raw << 8) | status, 1, IF_OK);
}
static void begin(const char *name, uint8_t mode, uint8_t channels)
{
    printf("%s", name);
    adc = (ad7124_t){.spi = &bus, .adc_mode = mode, .num_ch = channels, .wait_ms = wait_ms};
#ifdef REFERENCE_ADC_GPIO
    adc.cs_port = &port;
    adc.cs_pin = 7;
#else
    adc.select = select_adc;
#endif
    count = next_read = waits = transfers = 0;
    memset(output, 0x55, sizeof output);
    channel = got = 0xee;
}
static void end(int actual, int expected)
{
    assert(actual == expected && next_read == count && !selected && waits == transfers);
    printf(" -> %d ch=%u got=%u mode=%u n=%u status=%u err=%08lx last=%08lx", actual, (unsigned)channel, (unsigned)got,
           (unsigned)adc.adc_mode, (unsigned)adc.num_ch, (unsigned)adc.last_status, (unsigned long)adc.current_error,
           (unsigned long)adc.last_error);
    for (unsigned i = 0; i < 16; ++i) printf(" %08lx", (unsigned long)(uint32_t)output[i]);
    putchar('\n');
}

enum method { POLL, ONE, ALL };
static int sample(enum method method, uint8_t target)
{
    if (method == POLL) {
        uint32_t raw = (uint32_t)output[0];
        int r = ad7124_try_read_conversion(&adc, &raw, &channel);
        output[0] = (int32_t)raw;
        return r;
    }
    if (method == ONE) return ad7124_read_ch(&adc, target, output);
    return ad7124_read_all(&adc, output, target, &got);
}

static void check_faults(enum method method)
{
    for (unsigned from_data = 0; from_data <= 1; ++from_data) {
        for (unsigned flags = 1; flags <= 3; ++flags) {
            uint8_t status =
                ((flags & 1U) ? AD7124_STATUS_ERROR_FLAG : 0U) | ((flags & 2U) ? AD7124_STATUS_POR_FLAG : 0U);
            for (unsigned error_io = 0; error_io <= (flags & 1U); ++error_io) {
                begin("status fault", AD7124_MODE_CONT, 3);
                if (from_data) conversion(0x123456U, status);
                else expect_read(AD7124_REG_STATUS, status, 1, IF_OK);
                if (flags & 1U) expect_read(AD7124_REG_ERROR, 0x8a23bcU, 1, error_io ? IF_TIMEOUT : IF_OK);
                end(sample(method, 3), IF_ERR);
                assert(output[0] == 0x55555555 && adc.last_status == status && channel == 0xee);
                if (flags & 2U) assert(adc.num_ch == 0 && adc.adc_mode == AD7124_MODE_UNKNOWN);
                if (flags & 1U) assert(adc.last_error == (error_io ? AD7124_ERROR_UNREADABLE : 0x8a23bcU));
            }
        }
        begin("bus read failure", AD7124_MODE_CONT, 3);
        if (from_data) expect_read(AD7124_REG_STATUS, 0, 1, IF_OK);
        expect_read(from_data ? AD7124_REG_DATA : AD7124_REG_STATUS, 0, 1, IF_TIMEOUT);
        end(sample(method, 3), IF_ERR);
        assert(output[0] == 0x55555555);
    }
    begin("not ready", AD7124_MODE_CONT, 3);
    expect_read(AD7124_REG_STATUS, AD7124_STATUS_RDY, method == POLL ? 1 : 500, IF_OK);
    end(sample(method, 3), method == POLL ? 0 : IF_TIMEOUT);
    assert(output[0] == 0x55555555);

    begin("inactive mode", AD7124_MODE_IDLE, 3);
    end(sample(method, 3), IF_ERR);
}

/* A register-backed bus covers calibration's backup, readback and restoration.
 * A failed write may already have reached the ADC. Exercise both outcomes. */
static uint32_t registers[64];
static unsigned fail_at, error_reads, inject_on_error_read;
static uint32_t injected_error;
static int failed_write_applies;

static int cal_read(spi_if_t *spi, uint8_t *tx, uint8_t *rx, uint16_t length)
{
    assert(spi == &bus && selected && (tx[0] & 0xc0U) == 0x40U && length >= 2 && length <= 4);
    unsigned reg = tx[0] & 63U;
    if (reg == AD7124_REG_ERROR && ++error_reads == inject_on_error_read) registers[reg] = injected_error;
    printf(" R%02x", (unsigned)tx[0]);
    for (unsigned i = 1; i < length; ++i) {
        assert(tx[i] == 0);
        rx[i] = (uint8_t)(registers[reg] >> (8U * (length - i - 1U)));
        printf("%02x", (unsigned)rx[i]);
    }
    if (++transfers == fail_at) return IF_TIMEOUT;
    if (reg == AD7124_REG_ERROR) registers[reg] = 0;
    return IF_OK;
}
static int cal_write(spi_if_t *spi, uint8_t *tx, uint16_t length)
{
    assert(spi == &bus && selected && tx[0] < 64 && length >= 2 && length <= 4);
    uint32_t value = 0U;
    printf(" T%02x", (unsigned)tx[0]);
    for (unsigned i = 1; i < length; ++i) {
        value = (value << 8) | tx[i];
        printf("%02x", (unsigned)tx[i]);
    }
    int failed = ++transfers == fail_at;
    if (!failed || failed_write_applies) registers[tx[0]] = value;
    return failed ? IF_TIMEOUT : IF_OK;
}
static unsigned calibrate(uint8_t grounded, uint8_t gain, unsigned failure, int applies)
{
    const uint8_t ch = 2;
    begin("calibration", AD7124_MODE_CONT, 3);
    printf(" grounded=%u gain=%u failure=%u applies=%d", (unsigned)grounded, (unsigned)gain, failure, applies);
    adc.grounded_ainm = grounded;
    adc.use_avdd_reference = 1;
    memset(registers, 0, sizeof registers);
    registers[AD7124_REG_ADC_CTRL] = AD7124_ADC_POWER_MODE(AD7124_PWR_FULL) | AD7124_ADC_DATA_STATUS;
    for (unsigned i = 0; i < 3; ++i)
        registers[AD7124_REG_CH0 + i] =
            AD7124_CH_ENABLE | AD7124_CH_SETUP(i) | AD7124_CH_AINP(2U * i) | AD7124_CH_AINM(2U * i + 1U);
    registers[AD7124_REG_CFG0 + ch] = AD7124_CFG_REF_SEL(AD7124_REF_AVDD) | gain;
    registers[AD7124_REG_OFFSET0 + ch] = 0x887766U;
    registers[AD7124_REG_GAIN0 + ch] = 0x556644U;
    registers[AD7124_REG_ERROR_EN] = AD7124_DIAGNOSTIC_MASK;
    registers[AD7124_REG_ERROR] = AD7124_ERR_AINM_UV;
    printf(" error_read=%u inject=%lx", inject_on_error_read, (unsigned long)injected_error);
    error_reads = 0;
    fail_at = failure;
    failed_write_applies = applies;
    int result = ad7124_calibrate(&adc, ch);
    assert(!selected && waits == transfers);
    if (failure || (inject_on_error_read && injected_error == AD7124_ERR_ADC_SAT)) {
        assert(result != IF_OK);
    } else {
        assert(result == IF_OK && adc.adc_mode == AD7124_MODE_CONT && adc.num_ch == 3);
        assert(registers[AD7124_REG_ERROR_EN] == AD7124_DIAGNOSTIC_MASK && adc.cal_snapshot.valid);
    }
    const ad7124_cal_snapshot_t *snap = &adc.cal_snapshot;
    printf(" -> %d n=%u mode=%u status=%u current=%lx last=%lx", result, (unsigned)adc.num_ch, (unsigned)adc.adc_mode,
           (unsigned)adc.last_status, (unsigned long)adc.current_error, (unsigned long)adc.last_error);
    printf(" snapshot=%x,%x,%x,%lx,%lx,%lx,%u,%u", (unsigned)snap->control, (unsigned)snap->channel,
           (unsigned)snap->config, (unsigned long)snap->filter, (unsigned long)snap->error_enable,
           (unsigned long)snap->error, (unsigned)snap->status, (unsigned)snap->valid);
    for (unsigned i = 0; i < 64; ++i) printf(" %06lx", (unsigned long)registers[i]);
    putchar('\n');
    return transfers;
}

int main(void)
{
    bus.transfer = transfer;
    for (enum method m = POLL; m <= ALL; ++m) check_faults(m);

    for (uint8_t ch = 0; ch < 16; ++ch) {
        uint32_t raw = (0x81ace0U * ch) & 0xffffffU;
        begin("all channel tags", AD7124_MODE_SINGLE, 16);
        conversion(raw, ch);
        end(sample(POLL, 0), 1);
        assert(channel == ch && (uint32_t)output[0] == raw);
    }
    begin("poll ignores unconfigured channel", AD7124_MODE_CONT, 3);
    conversion(0xffffff, 3);
    end(sample(POLL, 0), IF_ERR);
    assert(channel == 0xee && output[0] == 0x55555555);

    begin("one by hardware tag", AD7124_MODE_CONT, 3);
    expect_read(AD7124_REG_STATUS, AD7124_STATUS_RDY, 499, IF_OK);
    conversion(0, 0);
    conversion(0xffffffU, 15);
    end(sample(ONE, 15), IF_OK);
    assert(output[0] == 0xffffff);
    begin("continuous tag budget", AD7124_MODE_CONT, 3);
    for (unsigned i = 0; i < 16; ++i) conversion(i, 1);
    end(sample(ONE, 0), IF_TIMEOUT);
    begin("single tag budget", AD7124_MODE_SINGLE, 3);
    conversion(0x800000, 1);
    end(sample(ONE, 0), IF_TIMEOUT);

    begin("snapshot reorders, skips repeated and outside tags", AD7124_MODE_CONT, 3);
    conversion(30, 2);
    conversion(9, 15);
    conversion(31, 2);
    conversion(10, 0);
    conversion(20, 1);
    end(sample(ALL, 3), IF_OK);
    assert(got == 3 && output[0] == 10 && output[1] == 20 && output[2] == 30);
    begin("incomplete snapshot", AD7124_MODE_CONT, 3);
    for (unsigned i = 0; i < 12; ++i) conversion(i, 2);
    end(sample(ALL, 3), IF_TIMEOUT);
    assert(got == 1 && output[2] == 0x55555555);
    begin("capacity", AD7124_MODE_CONT, 3);
    end(sample(ALL, 2), IF_ERR);
    begin("single cannot scan", AD7124_MODE_SINGLE, 3);
    end(sample(ALL, 3), IF_ERR);
    begin("single one-channel snapshot", AD7124_MODE_SINGLE, 1);
    conversion(0x654321U, 0);
    end(sample(ALL, 1), IF_OK);
    assert(got == 1 && output[0] == 0x654321);
    bus.transfer = cal_read;
    bus.send = cal_write;
    for (unsigned grounded = 0; grounded <= 1; ++grounded) {
        uint8_t gain = grounded ? 0U : 2U;
        unsigned budget = calibrate((uint8_t)grounded, gain, 0U, 0);
        for (unsigned fail = 1; fail <= budget; ++fail)
            for (int applies = 0; applies <= 1; ++applies) calibrate((uint8_t)grounded, gain, fail, applies);
    }
    for (inject_on_error_read = 1; inject_on_error_read <= 3; ++inject_on_error_read) {
        injected_error = AD7124_ERR_ADC_SAT;
        calibrate(1, 0, 0, 0);
        injected_error = AD7124_ERR_AINP_UV;
        calibrate(1, 0, 0, 0);
    }
    return 0;
}
