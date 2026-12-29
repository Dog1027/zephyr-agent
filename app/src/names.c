#include "names.h"

#include <stdio.h>
#include <strings.h>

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

const struct fasm_pin pins[NUM_PINS] = { DT_FOREACH_CHILD(AGENT_PINS, PIN) };

/* Programs know one set of GPIO registers, so there can only be one controller */
#define CONTROLLER(node) DT_DEP_ORD(DT_GPIO_CTLR(node, gpios))

#define CHECK_PIN(node)                                                                           \
    BUILD_ASSERT(PORT_GPIO_USABLE(DT_GPIO_PIN(node, gpios)),                                      \
        "agent-pins: this GPIO is not usable, see port.h of the board");                          \
    BUILD_ASSERT(CONTROLLER(node) * NUM_PINS == DT_FOREACH_CHILD_SEP(AGENT_PINS, CONTROLLER, (+)), \
        "agent-pins: all pins must be on the same GPIO controller");                              \
    BUILD_ASSERT(sizeof(PIN_NAME(node)) <= MAX_PIN_NAME + 1, "agent-pins: name is too long");
DT_FOREACH_CHILD(AGENT_PINS, CHECK_PIN)

/* The sum has the same value as the OR only if no bit occurs twice */
BUILD_ASSERT((DT_FOREACH_CHILD_SEP(AGENT_PINS, PIN_BIT, (+))) == PINS_MASK,
    "agent-pins: a GPIO is used twice");

#define FIELD(_name, _member, _perm)                                                              \
    {                                                                                             \
        .name = (_name), .offset = offsetof(struct fn_ctx, _member), .perm = (_perm)              \
    }

#define INPUT_FIELD(_name, _unit, _description, _read) FIELD(#_name, in[INPUT_##_name], FASM_R),

static const struct fasm_field fields[] = {
    FIELD("time_ms", time_ms, FASM_R),
    INPUTS(INPUT_FIELD)
    FIELD("s0", s[0], FASM_R | FASM_W),
    FIELD("s1", s[1], FASM_R | FASM_W),
    FIELD("s2", s[2], FASM_R | FASM_W),
    FIELD("s3", s[3], FASM_R | FASM_W),
    FIELD("s4", s[4], FASM_R | FASM_W),
    FIELD("s5", s[5], FASM_R | FASM_W),
    FIELD("s6", s[6], FASM_R | FASM_W),
    FIELD("s7", s[7], FASM_R | FASM_W),
};

static const struct fasm_reg regs[] = {
    { "GPIO_OUT_W1TS", PORT_GPIO_SET, PINS_MASK, FASM_W, FASM_REG_GPIO_SET },
    { "GPIO_OUT_W1TC", PORT_GPIO_CLEAR, PINS_MASK, FASM_W, FASM_REG_GPIO_CLEAR },
    { "GPIO_IN", PORT_GPIO_IN, 0, FASM_R, FASM_REG_GPIO_IN },
};

const struct fasm_env names_env = {
    .fields = fields,
    .num_fields = ARRAY_SIZE(fields),
    .regs = regs,
    .num_regs = ARRAY_SIZE(regs),
    .pins = pins,
    .num_pins = ARRAY_SIZE(pins),
};

const struct fasm_pin *names_find_pin(const char *name)
{
    char number[8];

    for (size_t i = 0; i < ARRAY_SIZE(pins); i++) {
        snprintf(number, sizeof(number), "GPIO%u", pins[i].gpio);
        if (strcasecmp(name, pins[i].name) == 0 || strcasecmp(name, number) == 0
            || strcasecmp(name, number + 4) == 0) {
            return &pins[i];
        }
    }
    return NULL;
}

bool names_pin_is_on(const struct fasm_pin *pin)
{
    bool high = (board_gpio_read() & BIT(pin->gpio)) != 0;

    return high != (pin->safe_level != 0);
}
