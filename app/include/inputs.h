/* Values with a number: the analog inputs and sensors of the node agent, for functions (ctx.<name>),
 * rules and the LLM. An input is only read while an active rule uses it, and when a command asks
 * for it.
 */
#ifndef INPUTS_H
#define INPUTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "board.h"

/* X(name, unit, description, time between two values in ms, read function) for each */
#define INPUTS(X) DT_FOREACH_CHILD_STATUS_OKAY_VARGS(AGENT_NODE, INPUT_AGENT, X)

#define INPUT_EXPAND(X, ...) X(__VA_ARGS__)
#define INPUT_UNIT(node) COND_CODE_1(AGENT_IS_SENSOR(node), (DT_PROP_OR(node, unit, "")), ("mV"))
/* Most sensors need some time for each value */
#define INPUT_PERIOD_MS(node) COND_CODE_1(AGENT_IS_SENSOR(node), (1000), (100))
#define INPUT_AGENT(node, X)                                                                      \
    COND_CODE_1(UTIL_OR(AGENT_IS_SENSOR(node), AGENT_IS_ANALOG(node)),                            \
        (INPUT_EXPAND(X, AGENT_TOKEN(node), INPUT_UNIT(node), DT_PROP(node, description),         \
            INPUT_PERIOD_MS(node), BOARD_READ(node))), ())

#define INPUT_INDEX(_name, _unit, _description, _period_ms, _read) INPUT_##_name,
enum { INPUTS(INPUT_INDEX) NUM_INPUTS };

struct input {
    const char *name;
    const char *unit;
    const char *description;
    uint32_t period_ms;
    int (*read)(int32_t *value); /* returns 0 or a negative error */
};
extern const struct input inputs[NUM_INPUTS];

/* In all masks, bits are indexes in inputs[] */

/* Those of the active rules: from now on, they are read regularly, and no others */
void inputs_use(uint32_t mask);

/* Reads these now, except for those that are read regularly. False if one of them cannot be read. */
bool inputs_read(uint32_t mask);

/* The last value; false if it cannot be read. Does not wait. */
bool inputs_get(size_t i, int32_t *value);

/* "temp every 1 s, analog0 every 100 ms" */
void inputs_describe(uint32_t mask, char *buf, size_t cap);

#endif
