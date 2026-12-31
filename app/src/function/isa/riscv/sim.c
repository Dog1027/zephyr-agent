/* Interpreter for the instructions that asm.c generates */
#include "function/isa.h"

#define INSN_RET  0x00098067U /* jr s3 */
#define INSN_CALL 0x000A00E7U /* jalr s4 */
#define INSN_TIMEOUT 0x000B0067U /* jr s6 */

static int32_t sext12(uint32_t v)
{
    return (int32_t)(v << 20) >> 20;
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

int32_t isa_sim_call(struct fsim *sim, const struct fasm_env *env, const uint32_t *code,
    size_t num_words)
{
    uint32_t x[32] = { 0 };
    size_t pc = 0;

    for (size_t i = 0; i < FASM_MAX_ARGS; i++) {
        x[10 + i] = (uint32_t)sim->args[i];
    }
    x[21] = (uint32_t)sim->budget; /* s5. s2 = ctx = 0 */
    while (pc < num_words) {
        uint32_t w = code[pc];
        uint32_t rd = (w >> 7) & 31;
        uint32_t f3 = (w >> 12) & 7;
        uint32_t f7 = w >> 25;
        uint32_t a = x[(w >> 15) & 31];
        uint32_t b = x[(w >> 20) & 31];
        int32_t jump = 4;

        if (w == INSN_RET) {
            sim->result = (int32_t)x[10];
            return (int32_t)x[17];
        }
        if (w == INSN_TIMEOUT) {
            return ISA_TIMEOUT;
        }
        if (w == INSN_CALL) {
            if (!fsim_call(sim, env, x[17], &x[10], &x[10])) {
                return -1;
            }
            pc++;
            continue;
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
            if (!fsim_access(sim, a + (uint32_t)sext12(w >> 20), false, &x[rd])) {
                return -1;
            }
            break;
        case 0x23:
            if (!fsim_access(sim, a + (uint32_t)sext12((f7 << 5) | rd), true, &b)) {
                return -1;
            }
            break;
        case 0x63:
            if (branch(f3, a, b)) {
                jump = sext12((((w >> 7) & 0x1E) | ((w >> 20) & 0x7E0) | ((w << 4) & 0x800)) >> 1) * 2
                    - (int32_t)((w >> 31) << 12);
            }
            break;
        case 0x6F: jump = (int32_t)(((w >> 20) & 0x7FE) | ((w >> 9) & 0x800)) - (int32_t)((w >> 31) << 12); break;
        default: return -1;
        }
        x[0] = 0;
        pc += (size_t)(jump / 4); /* before the start is after the end */
    }
    return -1;
}
