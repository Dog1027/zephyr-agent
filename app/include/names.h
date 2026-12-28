/* What functions may access: the ctx fields, registers and pins of README.md */
#ifndef NAMES_H
#define NAMES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "rvasm.h"

#define FN_NUM_STATE 8

/* Passed to every function; each function has its own copy */
struct fn_ctx {
    int32_t time_ms;
    int32_t temp; /* degrees Celsius */
    int32_t s[FN_NUM_STATE]; /* kept between calls, cleared on load */
};

struct pin {
    const char *name;
    uint8_t gpio;
    uint8_t safe_level; /* output when no function uses the pin */
    bool confirm; /* the agent must ask the user before enabling it */
};

/* Output pins that functions may drive. Keep GPIO12-17 (flash) and GPIO18-19
 * (USB) out of this list.
 */
#define NUM_PINS 1
extern const struct pin pins[NUM_PINS];
#define PINS_MASK (1U << 8)

/* gpio_busy is left at 0; the runtime fills it in */
extern const struct rvasm_env names_env;

#endif
