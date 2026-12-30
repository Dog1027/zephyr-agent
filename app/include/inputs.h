/* Values that the firmware reads regularly, for functions (ctx.<name>), rules and the LLM.
 *
 * To add one, write a function that reads it and add a line to INPUTS; everything else,
 * including what the LLM is told, follows from that. The analog inputs and the sensors come from the
 * devicetree.
 */
#ifndef INPUTS_H
#define INPUTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "board.h"

/* X(name, unit, description, read function). Whole numbers only: scale smaller units. */
#define INPUTS(X)                                                                                 \
    X(temp, "C", "chip temperature", board_read_temp)                            \
    DT_FOREACH_CHILD_STATUS_OKAY_VARGS(AGENT_NODE, INPUT_AGENT, X)

/* The analog inputs and sensors of the node agent */
#define INPUT_EXPAND(X, ...) X(__VA_ARGS__)
#define INPUT_UNIT(node) COND_CODE_1(AGENT_IS_SENSOR(node), (DT_PROP_OR(node, unit, "")), ("mV"))
#define INPUT_AGENT(node, X)                                                                      \
    COND_CODE_1(UTIL_OR(AGENT_IS_SENSOR(node), AGENT_IS_ANALOG(node)),                            \
        (INPUT_EXPAND(X, AGENT_TOKEN(node), INPUT_UNIT(node), DT_PROP(node, description),         \
            BOARD_READ(node))), ())

#define INPUT_INDEX(_name, _unit, _description, _read) INPUT_##_name,
enum { INPUTS(INPUT_INDEX) NUM_INPUTS };

struct input {
    const char *name;
    const char *unit;
    const char *description;
    int (*read)(int32_t *value); /* returns 0 or a negative error */
};
extern const struct input inputs[NUM_INPUTS];

/* Starts reading, 10 times per second */
void inputs_start(void);

/* The last value; false if the last attempt to read it failed */
bool inputs_get(size_t i, int32_t *value);

#endif
