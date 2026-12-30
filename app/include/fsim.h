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
    uint32_t pin_changes;
    uint32_t time_us; /* only wait_us and send_pulse_us take time */
    int32_t args[FASM_MAX_ARGS];
    int32_t result; /* of the last call */
    int32_t budget; /* for loops in one call, see ISA_BUDGET */
};

/* All values 0, all pins off, the budget as on the board */
void fsim_init(struct fsim *sim);

/* Load or store of 32 bits at an offset in ctx. Returns false if nothing is there. */
bool fsim_access(struct fsim *sim, uint32_t offset, bool store, uint32_t *value);

/* Function env->builtins[index]. Pins, send_pulse_us, wait_us and read_time_us work; all others return 0. */
bool fsim_call(struct fsim *sim, const struct fasm_env *env, uint32_t index, const uint32_t *args,
    uint32_t *result);

#endif
