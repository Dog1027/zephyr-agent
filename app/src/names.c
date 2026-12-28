#include "names.h"

#include <zephyr/dt-bindings/gpio/gpio.h>
#include <zephyr/sys/util.h>

#include "board.h"

/* Node names may contain characters that are not allowed in assembly: water-pump
 * becomes water_pump
 */
#define PIN_NAME(node) STRINGIFY(DT_NODE_FULL_NAME_TOKEN(node))

#define PIN(node)                                                                                 \
    {                                                                                             \
        .name = PIN_NAME(node),                                                                   \
        .description = DT_PROP(node, description),                                                \
        .gpio = DT_GPIO_PIN(node, gpios),                                                         \
        .safe_level = (DT_GPIO_FLAGS(node, gpios) & GPIO_ACTIVE_LOW) != 0,                        \
        .confirm = DT_PROP(node, confirm),                                                        \
    },

const struct rvasm_pin pins[NUM_PINS] = { DT_FOREACH_CHILD(AGENT_PINS, PIN) };

#define CHECK_PIN(node)                                                                           \
    BUILD_ASSERT(DT_GPIO_PIN(node, gpios) < 22, "agent-pins: the ESP32-C3 has GPIO0-21");         \
    BUILD_ASSERT(DT_GPIO_PIN(node, gpios) < 12 || DT_GPIO_PIN(node, gpios) > 19,                  \
        "agent-pins: GPIO12-17 are flash, GPIO18-19 are USB");                                    \
    BUILD_ASSERT(sizeof(PIN_NAME(node)) <= MAX_PIN_NAME + 1, "agent-pins: name is too long");
DT_FOREACH_CHILD(AGENT_PINS, CHECK_PIN)

/* The sum has the same value as the OR only if no bit occurs twice */
BUILD_ASSERT((DT_FOREACH_CHILD_SEP(AGENT_PINS, PIN_BIT, (+))) == PINS_MASK,
    "agent-pins: a GPIO is used twice");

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
