/* What all parts share. Without Zephyr, because the host tests use it as well. */
#ifndef BASE_H
#define BASE_H

#include <stdbool.h>
#include <stdint.h>

/* Of rules and functions, without the 0 at the end */
#define APP_MAX_NAME 31
/* Numbers that a function gets */
#define APP_MAX_ARGS 7

struct pin {
    const char *name;
    const char *description;
    uint8_t gpio;
    bool input; /* cannot be switched */
};

#endif
