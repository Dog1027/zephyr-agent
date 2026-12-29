/* Name tables shared by the host tests */
#ifndef TEST_ENV_H
#define TEST_ENV_H

#include "fasm.h"

#define CTX_IN_SIZE 12 /* read-only part of ctx */
#define CTX_SIZE    44

static const struct fasm_field test_fields[] = {
    { "time_ms", 0, FASM_R },
    { "temp", 4, FASM_R },
    { "gpio", 8, FASM_R },
    { "s0", 12, FASM_R | FASM_W },
    { "s1", 16, FASM_R | FASM_W },
    { "s2", 20, FASM_R | FASM_W },
    { "s3", 24, FASM_R | FASM_W },
    { "s4", 28, FASM_R | FASM_W },
    { "s5", 32, FASM_R | FASM_W },
    { "s6", 36, FASM_R | FASM_W },
    { "s7", 40, FASM_R | FASM_W },
};

static const struct fasm_reg test_regs[] = {
    { "GPIO_OUT_W1TS", 0x60004008, 0x000007FF, FASM_W, FASM_REG_GPIO_SET },
    { "GPIO_OUT_W1TC", 0x6000400C, 0x000007FF, FASM_W, FASM_REG_GPIO_CLEAR },
    { "GPIO_IN", 0x6000403C, 0, FASM_R, FASM_REG_GPIO_IN },
    /* Not real: low part >= 0x800, so the lui part must be rounded up */
    { "TEST_HI", 0x60004FFC, UINT32_MAX, FASM_R | FASM_W, FASM_REG_OTHER },
};

static const struct fasm_pin test_pins[] = {
    { "fan", "Fan", 10, 0, false },
    { "led", "LED", 8, 1, false }, /* active low */
};

static const struct fasm_env test_env = {
    .fields = test_fields,
    .num_fields = sizeof(test_fields) / sizeof(test_fields[0]),
    .regs = test_regs,
    .num_regs = sizeof(test_regs) / sizeof(test_regs[0]),
    .pins = test_pins,
    .num_pins = sizeof(test_pins) / sizeof(test_pins[0]),
    .gpio_busy = 1U << 5,
};

#endif
