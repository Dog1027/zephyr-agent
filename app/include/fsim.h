/* Runs assembled functions without touching the hardware, for tests only: it is not part
 * of the normal firmware.
 *
 * Executes the same machine code that is loaded later. Plain C without Zephyr
 * dependencies, like fasm.
 */
#ifndef FSIM_H
#define FSIM_H

#include "fasm.h"

#define FSIM_CTX_WORDS 16

struct fsim {
    uint32_t ctx[FSIM_CTX_WORDS];
    uint32_t gpio_out; /* levels of the output pins */
    uint32_t gpio_in; /* levels of all other pins */
};

/* All values 0, all pins at their safe level */
void fsim_init(struct fsim *sim, const struct fasm_env *env);

/* Load or store of 32 bits at addr: below 4 KB in ctx, otherwise a hardware register.
 * Returns false if nothing is there.
 */
bool fsim_access(struct fsim *sim, const struct fasm_env *env, uint32_t addr, bool store,
    uint32_t *value);

#endif
