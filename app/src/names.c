#include "names.h"

#include <zephyr/sys/util.h>

#include "board.h"

const struct rvasm_pin pins[NUM_PINS] = {
    { .name = "led", .gpio = 8, .safe_level = 1 /* active low: off */, .confirm = false },
};

#define FIELD(_name, _member, _perm)                                                              \
    {                                                                                             \
        .name = (_name), .offset = offsetof(struct fn_ctx, _member), .perm = (_perm)              \
    }

static const struct rvasm_field fields[] = {
    FIELD("time_ms", time_ms, RVASM_R),
    FIELD("temp", temp, RVASM_R),
    FIELD("s0", s[0], RVASM_R | RVASM_W),
    FIELD("s1", s[1], RVASM_R | RVASM_W),
    FIELD("s2", s[2], RVASM_R | RVASM_W),
    FIELD("s3", s[3], RVASM_R | RVASM_W),
    FIELD("s4", s[4], RVASM_R | RVASM_W),
    FIELD("s5", s[5], RVASM_R | RVASM_W),
    FIELD("s6", s[6], RVASM_R | RVASM_W),
    FIELD("s7", s[7], RVASM_R | RVASM_W),
};

static const struct rvasm_reg regs[] = {
    { "GPIO_OUT_W1TS", BOARD_GPIO_OUT_W1TS, PINS_MASK, RVASM_W, RVASM_REG_GPIO_SET },
    { "GPIO_OUT_W1TC", BOARD_GPIO_OUT_W1TC, PINS_MASK, RVASM_W, RVASM_REG_GPIO_CLEAR },
    { "GPIO_IN", BOARD_GPIO_IN, 0, RVASM_R, RVASM_REG_GPIO_IN },
};

const struct rvasm_env names_env = {
    .fields = fields,
    .num_fields = ARRAY_SIZE(fields),
    .regs = regs,
    .num_regs = ARRAY_SIZE(regs),
    .pins = pins,
    .num_pins = ARRAY_SIZE(pins),
};
