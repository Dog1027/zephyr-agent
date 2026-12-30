#include "names.h"

#include <stdio.h>
#include <strings.h>

#include <zephyr/sys/util.h>

#include "board.h"
#include "builtins.h"

#define PIN(node)                                                                                 \
    {                                                                                             \
        .name = AGENT_NAME(node),                                                                   \
        .description = DT_PROP(node, description),                                                \
        .gpio = PIN_GPIO(node),                                                         \
        .confirm = DT_PROP(node, confirm),                                                        \
        .input = AGENT_IS_INPUT_PIN(node),                                                        \
    },

const struct fasm_pin pins[NUM_PINS] = { AGENT_PINS(PIN) };

/* What the binding cannot check */
#define CHECK_NODE(node)                                                                          \
    BUILD_ASSERT(DT_NODE_HAS_STATUS(AGENT_DEVICE(node), okay),                                    \
        "agent: device of " AGENT_NAME(node) " points to a disabled node");                       \
    BUILD_ASSERT(AGENT_IS_PIN(node) + AGENT_IS_ANALOG(node) + AGENT_IS_SENSOR(node) == 1,         \
        "agent: device of " AGENT_NAME(node) " must be a child of gpio-leds or gpio-keys, "       \
        "a voltage-divider, or a sensor, which also needs channel and unit");                     \
    BUILD_ASSERT(AGENT_IS_SENSOR(node) == DT_NODE_HAS_PROP(node, unit),                           \
        "agent: " AGENT_NAME(node) ": a sensor needs channel and unit, others neither");          \
    BUILD_ASSERT(!DT_PROP(node, confirm) || (AGENT_IS_PIN(node) && !AGENT_IS_INPUT_PIN(node)),    \
        "agent: " AGENT_NAME(node) ": confirm is only for outputs");                              \
    BUILD_ASSERT(sizeof(AGENT_NAME(node)) <= MAX_PIN_NAME + 1,                                    \
        "agent: the name " AGENT_NAME(node) " is too long");
DT_FOREACH_CHILD_STATUS_OKAY(AGENT_NODE, CHECK_NODE)

#define CHECK_PIN(node)                                                                           \
    BUILD_ASSERT(PORT_GPIO_USABLE(PIN_GPIO(node)),                                                \
        "agent: the GPIO of " AGENT_NAME(node) " is not usable, see port.h of the board");
AGENT_PINS(CHECK_PIN)

/* Pins are identified by the number alone. All are equal if OR and AND are the same. */
#define PIN_PORT(node) DT_DEP_ORD(DT_GPIO_CTLR(AGENT_DEVICE(node), gpios))
#define OR_PORT(node)  | PIN_PORT(node)
#define AND_PORT(node) & PIN_PORT(node)
BUILD_ASSERT((0 AGENT_PINS(OR_PORT)) == (-1 AGENT_PINS(AND_PORT)),
    "agent: all GPIOs must be of the same controller");

/* The sum has the same value as the OR only if no bit occurs twice */
#define PLUS_BIT(node) + PIN_BIT(node)
BUILD_ASSERT((0 AGENT_PINS(PLUS_BIT)) == PINS_MASK, "agent: a GPIO number is used twice");

#define FIELD(_name, _member, _perm)                                                              \
    {                                                                                             \
        .name = (_name), .offset = offsetof(struct fn_ctx, _member), .perm = (_perm)              \
    }

#define INPUT_FIELD(_name, _unit, _description, _period_ms, _read) FIELD(#_name, in[INPUT_##_name], FASM_R),

/* pin[] has the same order as pins[] */
#define PIN_FIELD(node) FIELD(AGENT_NAME(node), pin[PIN_INDEX(node)], FASM_R),

static const struct fasm_field fields[] = {
    FIELD("time_ms", time_ms, FASM_R),
    INPUTS(INPUT_FIELD)
    AGENT_PINS(PIN_FIELD)
    FIELD("s0", s[0], FASM_R | FASM_W),
    FIELD("s1", s[1], FASM_R | FASM_W),
    FIELD("s2", s[2], FASM_R | FASM_W),
    FIELD("s3", s[3], FASM_R | FASM_W),
    FIELD("s4", s[4], FASM_R | FASM_W),
    FIELD("s5", s[5], FASM_R | FASM_W),
    FIELD("s6", s[6], FASM_R | FASM_W),
    FIELD("s7", s[7], FASM_R | FASM_W),
};

BUILD_ASSERT(ARRAY_SIZE(fields) <= 64);

uint32_t names_inputs(const struct fasm *as)
{
    /* The inputs are behind time_ms */
    return (uint32_t)((as->fields_in >> 1) & BIT64_MASK(NUM_INPUTS));
}

const struct fasm_env names_env = {
    .fields = fields,
    .num_fields = ARRAY_SIZE(fields),
    .builtins = builtins,
    .num_builtins = NUM_BUILTINS,
    .pins = pins,
    .num_pins = ARRAY_SIZE(pins),
    .vars_offset = offsetof(struct fn_ctx, var),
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
