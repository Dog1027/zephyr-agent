/* What assembly functions may access: the fields of ctx, the pins, and the functions of builtins.h */
#ifndef FN_ENV_H
#define FN_ENV_H

#include <stdint.h>

#include "fasm.h"
#include "names.h"

#define FN_NUM_STATE 8

/* Passed to every function; each function has its own copy */
struct fn_ctx {
    int32_t time_ms;
    int32_t s[FN_NUM_STATE]; /* kept between calls, cleared on load */
    int32_t pin[NUM_PINS]; /* 1 if on. ctx.led and so on */
};

extern const struct fasm_env fn_env;

#endif
