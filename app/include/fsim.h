/* Runs assembled functions without touching the hardware, for tests only: it is not part
 * of the normal firmware.
 *
 * Executes the same machine code that is loaded later. Plain C without Zephyr
 * dependencies, like fasm.
 */
#ifndef FSIM_H
#define FSIM_H

#include "fasm.h"

#define FSIM_CTX_WORDS 24

struct fsim {
    uint32_t ctx[FSIM_CTX_WORDS];
    uint32_t pins_on; /* bits are GPIO numbers */
};

/* All values 0, all pins off */
void fsim_init(struct fsim *sim);

/* Load or store of 32 bits at an offset in ctx. Returns false if nothing is there. */
bool fsim_access(struct fsim *sim, uint32_t offset, bool store, uint32_t *value);

/* Function env->calls[index]. Pins work; all others return 0. */
bool fsim_call(struct fsim *sim, const struct fasm_env *env, uint32_t index, const uint32_t *args,
    uint32_t *result);

#endif
