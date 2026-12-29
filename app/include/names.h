/* What programs may access: the ctx fields and pins, and the functions of calls.h */
#ifndef NAMES_H
#define NAMES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/devicetree.h>
#include <zephyr/devicetree/gpio.h>
#include <zephyr/sys/util.h>

#include "fasm.h"
#include "inputs.h"

/* From the agent-pins node of the devicetree */
#define AGENT_PINS DT_PATH(agent_pins)
#if !DT_NODE_EXISTS(AGENT_PINS)
#error "The devicetree overlay of this board has no agent-pins node"
#endif

#define MAX_PIN_NAME  23
#define NUM_PINS      DT_CHILD_NUM(AGENT_PINS)
#define PIN_BIT(node) BIT(DT_GPIO_PIN(node, gpios))
#define PINS_MASK     (DT_FOREACH_CHILD_SEP(AGENT_PINS, PIN_BIT, (|)))
extern const struct fasm_pin pins[NUM_PINS];

#define FN_NUM_STATE 8
#define FN_NO_VALUE  INT32_MIN /* of a shared value in ctx before the first one */

/* Passed to every function; each function has its own copy */
struct fn_ctx {
    int32_t time_ms;
    int32_t in[NUM_INPUTS]; /* ctx.temp and so on, see inputs.h */
    int32_t s[FN_NUM_STATE]; /* kept between calls, cleared on load */
    int32_t var[FASM_MAX_VARS]; /* shared values */
    int32_t pin[NUM_PINS]; /* 1 if on. ctx.led and so on */
};

/* By name, "GPIO8" or "8". NULL if there is none. */
const struct fasm_pin *names_find_pin(const char *name);

/* The runtime fills in gpio_busy and the shared values */
extern const struct fasm_env names_env;

#endif
