#include "fsim.h"

#include <string.h>

#include "isa.h"

static uint32_t pins_mask(const struct fasm_env *env)
{
    uint32_t mask = 0;

    for (size_t i = 0; i < env->num_pins; i++) {
        mask |= 1U << env->pins[i].gpio;
    }
    return mask;
}

void fsim_init(struct fsim *sim, const struct fasm_env *env)
{
    memset(sim, 0, sizeof(*sim));
    for (size_t i = 0; i < env->num_pins; i++) {
        sim->gpio_out |= (uint32_t)env->pins[i].safe_level << env->pins[i].gpio;
    }
}

bool fsim_access(struct fsim *sim, const struct fasm_env *env, uint32_t addr, bool store,
    uint32_t *value)
{
    if (addr < sizeof(sim->ctx) && addr % 4 == 0) {
        uint32_t *field = &sim->ctx[addr / 4];

        if (store) {
            *field = *value;
        }
        else {
            *value = *field;
        }
        return true;
    }

    for (size_t i = 0; i < env->num_regs; i++) {
        if (env->regs[i].addr != addr) {
            continue;
        }
        if (!store) {
            uint32_t out = pins_mask(env);

            *value = env->regs[i].kind == FASM_REG_GPIO_IN
                ? (sim->gpio_in & ~out) | (sim->gpio_out & out)
                : 0;
        }
        else if (env->regs[i].kind == FASM_REG_GPIO_SET) {
            sim->gpio_out |= *value;
        }
        else if (env->regs[i].kind == FASM_REG_GPIO_CLEAR) {
            sim->gpio_out &= ~*value;
        }
        return true;
    }
    return false;
}
