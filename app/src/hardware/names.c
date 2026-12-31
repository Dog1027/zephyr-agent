#include "names.h"

#include <stdio.h>
#include <strings.h>

#include <zephyr/sys/util.h>

#include "board.h"

#define PIN(node)                                                                                 \
    {                                                                                             \
        .name = AGENT_NAME(node),                                                                   \
        .description = DT_PROP(node, description),                                                \
        .gpio = PIN_GPIO(node),                                                         \
        .input = AGENT_IS_INPUT_PIN(node),                                                        \
    },

const struct pin pins[NUM_PINS] = { AGENT_PINS(PIN) };

/* What the binding cannot check */
#define CHECK_NODE(node)                                                                          \
    BUILD_ASSERT(DT_NODE_HAS_STATUS(AGENT_DEVICE(node), okay),                                    \
        "agent: device of " AGENT_NAME(node) " points to a disabled node");                       \
    BUILD_ASSERT(sizeof(AGENT_NAME(node)) <= NAMES_MAX_PIN + 1,                                    \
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

const struct pin *names_find_pin(const char *name)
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
