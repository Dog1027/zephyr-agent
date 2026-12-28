#include "rvsim.h"

#include <string.h>

/* Address of ctx in the simulation; no hardware register is below 4 KB */
#define CTX_BASE 0U

#define INSN_RET 0x00008067U

static int32_t sext12(uint32_t v)
{
    return (int32_t)(v << 20) >> 20;
}

static uint32_t pins_mask(const struct rvasm_env *env)
{
    uint32_t mask = 0;

    for (size_t i = 0; i < env->num_pins; i++) {
        mask |= 1U << env->pins[i].gpio;
    }
    return mask;
}

void rvsim_init(struct rvsim *sim, const struct rvasm_env *env)
{
    memset(sim, 0, sizeof(*sim));
    for (size_t i = 0; i < env->num_pins; i++) {
        sim->gpio_out |= (uint32_t)env->pins[i].safe_level << env->pins[i].gpio;
    }
}

/* Load or store at addr. Returns false if nothing is there. */
static bool access(struct rvsim *sim, const struct rvasm_env *env, uint32_t addr, bool store,
    uint32_t *value)
{
    if (addr - CTX_BASE < sizeof(sim->ctx) && addr % 4 == 0) {
        uint32_t *field = &sim->ctx[(addr - CTX_BASE) / 4];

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

            *value = env->regs[i].kind == RVASM_REG_GPIO_IN
                ? (sim->gpio_in & ~out) | (sim->gpio_out & out)
                : 0;
        }
        else if (env->regs[i].kind == RVASM_REG_GPIO_SET) {
            sim->gpio_out |= *value;
        }
        else if (env->regs[i].kind == RVASM_REG_GPIO_CLEAR) {
            sim->gpio_out &= ~*value;
        }
        return true;
    }
    return false;
}

/* op and op-imm without the M extension; alt is bit 30 */
static uint32_t alu(uint32_t f3, bool alt, uint32_t a, uint32_t b)
{
    switch (f3) {
    case 0: return alt ? a - b : a + b;
    case 1: return a << (b & 31);
    case 2: return (int32_t)a < (int32_t)b;
    case 3: return a < b;
    case 4: return a ^ b;
    case 5: return alt ? (uint32_t)((int32_t)a >> (b & 31)) : a >> (b & 31);
    case 6: return a | b;
    default: return a & b;
    }
}

/* The special cases are those of the RISC-V manual: division never traps */
static bool muldiv(uint32_t f3, uint32_t a, uint32_t b, uint32_t *res)
{
    bool overflow = a == 0x80000000U && b == UINT32_MAX;

    switch (f3) {
    case 0: *res = a * b; return true;
    case 4:
        *res = b == 0 ? UINT32_MAX : overflow ? a : (uint32_t)((int32_t)a / (int32_t)b);
        return true;
    case 5: *res = b == 0 ? UINT32_MAX : a / b; return true;
    case 6:
        *res = b == 0 ? a : overflow ? 0 : (uint32_t)((int32_t)a % (int32_t)b);
        return true;
    case 7: *res = b == 0 ? a : a % b; return true;
    default: return false;
    }
}

static bool branch(uint32_t f3, uint32_t a, uint32_t b)
{
    switch (f3) {
    case 0: return a == b;
    case 1: return a != b;
    case 4: return (int32_t)a < (int32_t)b;
    case 5: return (int32_t)a >= (int32_t)b;
    case 6: return a < b;
    default: return a >= b;
    }
}

int32_t rvsim_call(struct rvsim *sim, const struct rvasm_env *env, const uint32_t *code,
    size_t num_words)
{
    uint32_t x[32] = { 0 };
    size_t pc = 0;

    x[10] = CTX_BASE;
    /* Jumps only go forward, so this ends */
    while (pc < num_words) {
        uint32_t w = code[pc];
        uint32_t rd = (w >> 7) & 31;
        uint32_t f3 = (w >> 12) & 7;
        uint32_t f7 = w >> 25;
        uint32_t a = x[(w >> 15) & 31];
        uint32_t b = x[(w >> 20) & 31];
        uint32_t jump = 4;

        if (w == INSN_RET) {
            return (int32_t)x[10];
        }
        switch (w & 0x7F) {
        case 0x37: x[rd] = w & 0xFFFFF000U; break;
        case 0x13:
            x[rd] = alu(f3, f3 == 5 && (f7 & 0x20) != 0, a, (uint32_t)sext12(w >> 20));
            break;
        case 0x33:
            if (f7 != 1) {
                x[rd] = alu(f3, (f7 & 0x20) != 0, a, b);
            }
            else if (!muldiv(f3, a, b, &x[rd])) {
                return -1;
            }
            break;
        case 0x03:
            if (!access(sim, env, a + (uint32_t)sext12(w >> 20), false, &x[rd])) {
                return -1;
            }
            break;
        case 0x23:
            if (!access(sim, env, a + (uint32_t)sext12((f7 << 5) | rd), true, &b)) {
                return -1;
            }
            break;
        case 0x63:
            if (branch(f3, a, b)) {
                jump = ((w >> 7) & 0x1E) | ((w >> 20) & 0x7E0) | ((w << 4) & 0x800);
            }
            break;
        case 0x6F: jump = ((w >> 20) & 0x7FE) | ((w >> 9) & 0x800); break;
        default: return -1;
        }
        if (jump < 4) {
            return -1;
        }
        x[0] = 0;
        pc += jump / 4;
    }
    return -1;
}

static uint32_t actual_value(const struct rvsim *sim, const struct rvasm_env *env,
    const struct rvasm_assign *a)
{
    if (a->kind == RVASM_NAME_PIN) {
        const struct rvasm_pin *pin = &env->pins[a->index];

        return ((sim->gpio_out >> pin->gpio) & 1) != pin->safe_level;
    }
    return sim->ctx[env->fields[a->index].offset / 4];
}

bool rvsim_test(const struct rvasm *as, const struct rvasm_env *env, struct rvsim *sim,
    struct rvsim_failure *failure)
{
    uint32_t *time = NULL;

    rvsim_init(sim, env);
    memset(failure, 0, sizeof(*failure));
    for (size_t i = 0; i < env->num_fields; i++) {
        if (env->fields[i].offset / 4 >= RVSIM_CTX_WORDS) {
            failure->ret = -1;
            return false;
        }
        if (strcmp(env->fields[i].name, "time_ms") == 0) {
            time = &sim->ctx[env->fields[i].offset / 4];
        }
    }

    for (size_t t = 0; t < as->num_tests; t++) {
        const struct rvasm_test *test = &as->tests[t];
        const struct rvasm_assign *a = &as->assigns[test->first];

        failure->test = t;
        for (size_t i = 0; i < test->num_inputs; i++, a++) {
            if (a->kind == RVASM_NAME_REG) {
                sim->gpio_in = a->value;
            }
            else {
                sim->ctx[env->fields[a->index].offset / 4] = a->value;
            }
        }
        for (uint32_t call = 1; call <= test->calls; call++) {
            failure->call = call;
            failure->ret = rvsim_call(sim, env, as->code, as->num_words);
            if (failure->ret != 0) {
                return false;
            }
            if (time != NULL) {
                *time += as->period_ms;
            }
        }
        for (size_t i = 0; i < test->num_expected; i++, a++) {
            failure->assign = (size_t)(a - as->assigns);
            failure->actual = actual_value(sim, env, a);
            if (failure->actual != a->value) {
                return false;
            }
        }
    }
    return true;
}
