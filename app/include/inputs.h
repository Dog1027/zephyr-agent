/* What can be read by name, as a number: time_ms, clock (minutes of the day), and the values of devices.h. For conditions
 * of rules, and for the arguments of functions.
 */
#ifndef INPUTS_H
#define INPUTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Returns -1 if there is none with this name. The number stays valid. */
int inputs_find(const char *name);
/* In thousandths. False if it has no value now. */
bool inputs_read(int input, int64_t *milli);
/* All names, each with a space in front */
void inputs_names(char *buf, size_t cap);

/* An argument of a function */
struct input_arg {
    bool is_input;
    int32_t value; /* or see inputs_find() */
};

/* A number, decimal or hexadecimal with 0x, the name of a pin for its GPIO, or an input such as temp.die_temp.
 * False if it is something else.
 */
bool inputs_parse_arg(const char *word, struct input_arg *arg);
/* Inputs are rounded to a whole number. False if it has no value now. */
bool inputs_read_arg(const struct input_arg *arg, int32_t *value);

#endif
