#include "names.h"

#include <stdio.h>
#include <strings.h>

#include <zephyr/sys/util.h>

#include "board.h"
#include "builtins.h"

/* Node names may contain characters that are not allowed in assembly: water-pump
 * becomes water_pump
 */
#define PIN_NAME(node) STRINGIFY(DT_NODE_FULL_NAME_TOKEN(node))

#define PIN(node)                                                                                 \
    {                                                                                             \
        .name = PIN_NAME(node),                                                                   \
        .description = DT_PROP(node, description),                                                \
        .gpio = PIN_GPIO(node),                                                         \
        .confirm = DT_PROP(node, confirm),                                                        \
        .input = DT_PROP(node, input),                                                            \
    },

const struct fasm_pin pins[NUM_PINS] = { DT_FOREACH_CHILD_STATUS_OKAY(AGENT_PINS, PIN) };

#define CHECK_PIN(node)                                                                           \
    BUILD_ASSERT(DT_NODE_HAS_PROP(node, device) + DT_NODE_HAS_PROP(node, gpios) == 1,             \
        "agent-pins: each pin needs either device or gpios");                                     \
    BUILD_ASSERT(DT_NODE_HAS_STATUS(PIN_NODE(node), okay),                                        \
        "agent-pins: device points to a disabled node");                                          \
    BUILD_ASSERT(PORT_GPIO_USABLE(PIN_GPIO(node)),                                      \
        "agent-pins: this GPIO is not usable, see port.h of the board");                          \
    BUILD_ASSERT(sizeof(PIN_NAME(node)) <= MAX_PIN_NAME + 1, "agent-pins: name is too long");
DT_FOREACH_CHILD_STATUS_OKAY(AGENT_PINS, CHECK_PIN)

/* Pins are identified by the number alone. All are equal if OR and AND are the same. */
#define PIN_PORT(node) DT_DEP_ORD(DT_GPIO_CTLR(PIN_NODE(node), gpios))
BUILD_ASSERT((DT_FOREACH_CHILD_STATUS_OKAY_SEP(AGENT_PINS, PIN_PORT, (|)))
    == (DT_FOREACH_CHILD_STATUS_OKAY_SEP(AGENT_PINS, PIN_PORT, (&))),
    "agent-pins: all GPIOs must be of the same controller");

/* The sum has the same value as the OR only if no bit occurs twice */
BUILD_ASSERT((DT_FOREACH_CHILD_STATUS_OKAY_SEP(AGENT_PINS, PIN_BIT, (+))) == PINS_MASK,
    "agent-pins: a GPIO number is used twice");

#define FIELD(_name, _member, _perm)                                                              \
    {                                                                                             \
        .name = (_name), .offset = offsetof(struct fn_ctx, _member), .perm = (_perm)              \
    }

#define INPUT_FIELD(_name, _unit, _description, _read) FIELD(#_name, in[INPUT_##_name], FASM_R),

/* pin[] has the same order as pins[] */
#define PIN_FIELD(node) FIELD(PIN_NAME(node), pin[PIN_INDEX(node)], FASM_R),

static const struct fasm_field fields[] = {
    FIELD("time_ms", time_ms, FASM_R),
    INPUTS(INPUT_FIELD)
    DT_FOREACH_CHILD_STATUS_OKAY(AGENT_PINS, PIN_FIELD)
    FIELD("s0", s[0], FASM_R | FASM_W),
    FIELD("s1", s[1], FASM_R | FASM_W),
    FIELD("s2", s[2], FASM_R | FASM_W),
    FIELD("s3", s[3], FASM_R | FASM_W),
    FIELD("s4", s[4], FASM_R | FASM_W),
    FIELD("s5", s[5], FASM_R | FASM_W),
    FIELD("s6", s[6], FASM_R | FASM_W),
    FIELD("s7", s[7], FASM_R | FASM_W),
};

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
