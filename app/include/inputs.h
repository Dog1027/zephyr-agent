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
    INPUTS_ANALOG(X)                                                                              \
    INPUTS_SENSORS(X)

#define INPUT_EXPAND(X, ...) X(__VA_ARGS__)

#ifdef BOARD_ANALOG
#define INPUTS_ANALOG(X) DT_FOREACH_CHILD_STATUS_OKAY_VARGS(BOARD_ANALOG, INPUT_ANALOG, X)
#define INPUT_ANALOG(node, X)                                                                     \
    INPUT_EXPAND(X, DT_NODE_FULL_NAME_TOKEN(node), "mV", DT_PROP(node, description), BOARD_READ_ANALOG(node))
#else
#define INPUTS_ANALOG(X)
#endif

#ifdef BOARD_SENSORS
#define INPUTS_SENSORS(X) DT_FOREACH_CHILD_STATUS_OKAY_VARGS(BOARD_SENSORS, INPUT_SENSOR, X)
#define INPUT_SENSOR(node, X)                                                                     \
    INPUT_EXPAND(X, DT_NODE_FULL_NAME_TOKEN(node), DT_PROP(node, unit), DT_PROP(node, description), \
        BOARD_READ_SENSOR(node))
#else
#define INPUTS_SENSORS(X)
#endif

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
