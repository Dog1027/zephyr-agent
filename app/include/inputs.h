/* Values that the firmware reads regularly, for functions (ctx.<name>), rules and the LLM.
 *
 * To add one, write a function that reads it and add a line to INPUTS; everything else,
 * including what the LLM is told, follows from that.
 */
#ifndef INPUTS_H
#define INPUTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "board.h"

/* X(name, unit, description, read function). Whole numbers only: scale smaller units. */
#define INPUTS(X) X(temp, "C", "chip temperature, degrees Celsius", board_read_temp)

#define INPUT_INDEX(_name, _unit, _description, _read) INPUT_##_name,
enum { INPUTS(INPUT_INDEX) NUM_INPUTS };

struct input {
    const char *name;
    const char *unit;
    const char *description;
    int (*read)(int32_t *value); /* returns 0 or a negative error */
};
extern const struct input inputs[NUM_INPUTS];

/* Starts reading, once per second */
void inputs_start(void);

/* The last value; false if the last attempt to read it failed */
bool inputs_get(size_t i, int32_t *value);

#endif
