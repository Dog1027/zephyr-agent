/* Name tables shared by the host tests */
#ifndef TEST_ENV_H
#define TEST_ENV_H

#include "rvasm.h"

#define CTX_IN_SIZE 12 /* read-only part of ctx */
#define CTX_SIZE    44

static const struct rvasm_field test_fields[] = {
    { "time_ms", 0, RVASM_R },
    { "temp", 4, RVASM_R },
    { "gpio", 8, RVASM_R },
    { "s0", 12, RVASM_R | RVASM_W },
    { "s1", 16, RVASM_R | RVASM_W },
    { "s2", 20, RVASM_R | RVASM_W },
    { "s3", 24, RVASM_R | RVASM_W },
    { "s4", 28, RVASM_R | RVASM_W },
    { "s5", 32, RVASM_R | RVASM_W },
    { "s6", 36, RVASM_R | RVASM_W },
    { "s7", 40, RVASM_R | RVASM_W },
};

static const struct rvasm_reg test_regs[] = {
    { "GPIO_OUT_W1TS", 0x60004008, 0x000007FF, RVASM_W, RVASM_REG_GPIO_SET },
    { "GPIO_OUT_W1TC", 0x6000400C, 0x000007FF, RVASM_W, RVASM_REG_GPIO_CLEAR },
    { "GPIO_IN", 0x6000403C, 0, RVASM_R, RVASM_REG_GPIO_IN },
    /* Not real: low part >= 0x800, so the lui part must be rounded up */
    { "TEST_HI", 0x60004FFC, UINT32_MAX, RVASM_R | RVASM_W, RVASM_REG_OTHER },
};

static const struct rvasm_pin test_pins[] = {
    { "fan", "Fan", 10, 0, false },
    { "led", "LED", 8, 1, false }, /* active low */
};

static const struct rvasm_env test_env = {
    .fields = test_fields,
    .num_fields = sizeof(test_fields) / sizeof(test_fields[0]),
    .regs = test_regs,
    .num_regs = sizeof(test_regs) / sizeof(test_regs[0]),
    .pins = test_pins,
    .num_pins = sizeof(test_pins) / sizeof(test_pins[0]),
    .gpio_busy = 1U << 5,
};

#endif
