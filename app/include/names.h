/* What functions may access: the ctx fields and pins, and the functions of builtins.h */
#ifndef NAMES_H
#define NAMES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/devicetree.h>
#include <zephyr/devicetree/gpio.h>
#include <zephyr/sys/util.h>

#include "agent_node.h"
#include "fasm.h"
#include "inputs.h"

#if AGENT_NUM_PINS == 0
#error "The node agent needs at least one pin that is not disabled"
#endif

#define MAX_PIN_NAME  23
#define NUM_PINS      AGENT_NUM_PINS
#define PIN_GPIO(node) DT_GPIO_PIN(AGENT_DEVICE(node), gpios)
#define PIN_BIT(node)  BIT(PIN_GPIO(node))
#define PIN_OR_BIT(node) | PIN_BIT(node)
/* Not a macro: it is needed while going through other nodes, and macros do not nest */
enum { PINS_MASK = 0 AGENT_PINS(PIN_OR_BIT) };
/* Index in pins[]. Not DT_NODE_CHILD_IDX(), which also counts other nodes. */
#define PIN_INDEX(node) _CONCAT(PIN_INDEX_, AGENT_TOKEN(node))
#define PIN_INDEX_ITEM(node) PIN_INDEX(node),
enum { AGENT_PINS(PIN_INDEX_ITEM) };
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

/* The inputs that an assembled function reads, bits are indexes in inputs[] */
uint32_t names_inputs(const struct fasm *as);

/* The runtime fills in the shared values */
extern const struct fasm_env names_env;

#endif
