/* Runs assembled functions from RAM: for the command function and the tests. Rules only use functions.h. */
#ifndef FUNCTION_EXEC_H
#define FUNCTION_EXEC_H

#include <stdint.h>

#include "fasm.h"
#include "fn_env.h"
#include "functions.h"

/* The slot for running one once, only in the main thread */
#define FUNCTION_ONCE (FUNCTIONS_SLOTS - 1)

struct function_outcome {
    int32_t status; /* as functions_run() */
    int32_t result; /* what was in a0 at the end */
    int32_t s[FN_NUM_STATE];
};

/* Puts it into a free slot, for a rule. -1 if there is none. */
int function_install(const struct fasm *as);
/* A new version, with a new state */
void function_replace(uint8_t slot, const struct fasm *as);

/* Runs it once, right now */
void function_run_once(const struct fasm *as, const int32_t args[FASM_MAX_ARGS], struct function_outcome *state);

/* After the last run */
void function_get_outcome(uint8_t slot, struct function_outcome *state);

#endif
