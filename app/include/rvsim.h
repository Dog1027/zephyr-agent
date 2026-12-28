/* Runs assembled functions without touching the hardware, for .test lines.
 *
 * Executes the same machine code that is loaded later. Plain C without Zephyr
 * dependencies, like rvasm.
 */
#ifndef RVSIM_H
#define RVSIM_H

#include "rvasm.h"

#define RVSIM_CTX_WORDS 16

struct rvsim {
    uint32_t ctx[RVSIM_CTX_WORDS];
    uint32_t gpio_out; /* levels of the output pins */
    uint32_t gpio_in; /* levels of all other pins */
};

/* All values 0, all pins at their safe level */
void rvsim_init(struct rvsim *sim, const struct rvasm_env *env);

/* Calls the function once. Returns its result (0 or the number of fail), or -1 if
 * the code does something the assembler should have refused.
 */
int32_t rvsim_call(struct rvsim *sim, const struct rvasm_env *env, const uint32_t *code,
    size_t num_words);

/* First .test line that is not fulfilled */
struct rvsim_failure {
    size_t test; /* into as->tests */
    uint32_t call; /* 1 = first call of this line */
    int32_t ret; /* not 0: the function failed; otherwise see below */
    size_t assign; /* into as->assigns: the expected value ... */
    uint32_t actual; /* ... and the one found instead */
};

/* Runs all .test lines of an assembled program as one scenario: values and pins
 * are kept from line to line, ctx.time_ms advances by one period per call.
 * Returns true if all are fulfilled. sim holds the final state.
 */
bool rvsim_test(const struct rvasm *as, const struct rvasm_env *env, struct rvsim *sim,
    struct rvsim_failure *failure);

#endif
