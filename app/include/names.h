/* What functions may access: the ctx fields and pins, and the functions of builtins.h */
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

#if DT_CHILD_NUM_STATUS_OKAY(AGENT_PINS) == 0
#error "agent-pins needs at least one node that is not disabled"
#endif

#define MAX_PIN_NAME  23
#define NUM_PINS      DT_CHILD_NUM_STATUS_OKAY(AGENT_PINS)
/* The node with the property gpios: the pin itself, or what device points to */
#define PIN_NODE(node) COND_CODE_1(DT_NODE_HAS_PROP(node, device), (DT_PHANDLE(node, device)), (node))
#define PIN_GPIO(node) DT_GPIO_PIN(PIN_NODE(node), gpios)
#define PIN_BIT(node)  BIT(PIN_GPIO(node))
#define PINS_MASK     (DT_FOREACH_CHILD_STATUS_OKAY_SEP(AGENT_PINS, PIN_BIT, (|)))
/* Index in pins[]. Not DT_NODE_CHILD_IDX(), which also counts disabled nodes. */
#define PIN_INDEX(node) _CONCAT(PIN_INDEX_, DT_NODE_FULL_NAME_TOKEN(node))
#define PIN_INDEX_ITEM(node) PIN_INDEX(node),
enum { DT_FOREACH_CHILD_STATUS_OKAY(AGENT_PINS, PIN_INDEX_ITEM) };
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

/* The runtime fills in the shared values */
extern const struct fasm_env names_env;

#endif
