#include "fsim.h"

#include "isa.h"

#include <string.h>

void fsim_init(struct fsim *sim)
{
    memset(sim, 0, sizeof(*sim));
    sim->budget = ISA_BUDGET;
}

bool fsim_access(struct fsim *sim, uint32_t offset, bool store, uint32_t *value)
{
    if (offset >= sizeof(sim->ctx) || offset % 4 != 0) {
        return false;
    }
    if (store) {
        sim->ctx[offset / 4] = *value;
    }
    else {
        *value = sim->ctx[offset / 4];
    }
    return true;
}

bool fsim_call(struct fsim *sim, const struct fasm_env *env, uint32_t index, const uint32_t *args,
    uint32_t *result)
{
    uint32_t bit = 1U << (args[0] & 31);
    uint32_t value = 0; /* result may be the same memory as args */

    if (index >= env->num_builtins) {
        return false;
    }
    if (strcmp(env->builtins[index].name, "pin_set") == 0) {
        uint32_t before = sim->pins_on;

        sim->pins_on = args[1] != 0 ? before | bit : before & ~bit;
        sim->pin_changes += sim->pins_on != before;
    }
    else if (strcmp(env->builtins[index].name, "pin_get") == 0) {
        value = (sim->pins_on & bit) != 0;
    }
    else if (strcmp(env->builtins[index].name, "delay_us") == 0) {
        sim->time_us += args[0];
    }
    else if (strcmp(env->builtins[index].name, "time_us") == 0) {
        value = sim->time_us;
    }
    *result = (env->builtins[index].flags & FASM_BUILTIN_NO_RESULT) != 0 ? args[0] : value;
    return true;
}
