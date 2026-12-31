/* Assembler for a subset of RV32IM */
#include "function/isa.h"

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

enum {
    REG_ZERO = 0,
    REG_RA = 1,
    REG_A0 = 10,
    REG_A7 = 17, /* reserved: index of the called function, and the status at the end */
    /* Set by isa_call() */
    REG_S2 = 18, /* ctx */
    REG_S3 = 19, /* return address */
    REG_S4 = 20, /* isa_service */
    REG_S5 = 21, /* what is left of ISA_BUDGET */
    REG_S6 = 22, /* where to go when it is used up */
};

enum format {
    FMT_R, /* rd, rs1, rs2 */
    FMT_I, /* rd, rs1, imm */
    FMT_SHIFT, /* rd, rs1, 0-31 */
    FMT_LOAD, /* rd, name */
    FMT_STORE, /* rs, name */
    FMT_BRANCH, /* rs1, rs2, label */
    FMT_BRANCH_SWAP, /* rs2, rs1, label */
    FMT_BRANCH_ZERO, /* rs1, label: compare with zero */
    FMT_BRANCH_ZERO_SWAP, /* rs2, label */
    FMT_J, /* label */
    FMT_LI, /* rd, imm */
    FMT_MV, /* rd, rs */
    FMT_RET,
    FMT_FAIL, /* 1-255 */
    FMT_CALL, /* name */
};

struct insn {
    char name[6];
    uint8_t fmt;
    uint32_t base; /* opcode, funct3 and funct7 */
};

#define OP(f7, f3) (((uint32_t)(f7) << 25) | ((uint32_t)(f3) << 12) | 0x33U)
#define OPI(f7, f3) (((uint32_t)(f7) << 25) | ((uint32_t)(f3) << 12) | 0x13U)
#define BR(f3) (((uint32_t)(f3) << 12) | 0x63U)

#define INSN_ADDI 0x00000013U
#define INSN_LUI 0x00000037U
#define INSN_LW 0x00002003U
#define INSN_SW 0x00002023U
#define INSN_JAL 0x0000006FU
#define INSN_JALR 0x00000067U

static const struct insn insns[] = {
    { "add", FMT_R, OP(0x00, 0) },
    { "sub", FMT_R, OP(0x20, 0) },
    { "sll", FMT_R, OP(0x00, 1) },
    { "slt", FMT_R, OP(0x00, 2) },
    { "sltu", FMT_R, OP(0x00, 3) },
    { "xor", FMT_R, OP(0x00, 4) },
    { "srl", FMT_R, OP(0x00, 5) },
    { "sra", FMT_R, OP(0x20, 5) },
    { "or", FMT_R, OP(0x00, 6) },
    { "and", FMT_R, OP(0x00, 7) },
    { "mul", FMT_R, OP(0x01, 0) },
    { "div", FMT_R, OP(0x01, 4) },
    { "divu", FMT_R, OP(0x01, 5) },
    { "rem", FMT_R, OP(0x01, 6) },
    { "remu", FMT_R, OP(0x01, 7) },
    { "addi", FMT_I, OPI(0, 0) },
    { "slti", FMT_I, OPI(0, 2) },
    { "sltiu", FMT_I, OPI(0, 3) },
    { "xori", FMT_I, OPI(0, 4) },
    { "ori", FMT_I, OPI(0, 6) },
    { "andi", FMT_I, OPI(0, 7) },
    { "slli", FMT_SHIFT, OPI(0x00, 1) },
    { "srli", FMT_SHIFT, OPI(0x00, 5) },
    { "srai", FMT_SHIFT, OPI(0x20, 5) },
    { "lw", FMT_LOAD, INSN_LW },
    { "sw", FMT_STORE, INSN_SW },
    { "beq", FMT_BRANCH, BR(0) },
    { "bne", FMT_BRANCH, BR(1) },
    { "blt", FMT_BRANCH, BR(4) },
    { "bge", FMT_BRANCH, BR(5) },
    { "bltu", FMT_BRANCH, BR(6) },
    { "bgeu", FMT_BRANCH, BR(7) },
    { "bgt", FMT_BRANCH_SWAP, BR(4) },
    { "ble", FMT_BRANCH_SWAP, BR(5) },
    { "bgtu", FMT_BRANCH_SWAP, BR(6) },
    { "bleu", FMT_BRANCH_SWAP, BR(7) },
    { "beqz", FMT_BRANCH_ZERO, BR(0) },
    { "bnez", FMT_BRANCH_ZERO, BR(1) },
    { "bltz", FMT_BRANCH_ZERO, BR(4) },
    { "bgez", FMT_BRANCH_ZERO, BR(5) },
    { "bgtz", FMT_BRANCH_ZERO_SWAP, BR(4) },
    { "blez", FMT_BRANCH_ZERO_SWAP, BR(5) },
    { "j", FMT_J, INSN_JAL },
    { "li", FMT_LI, 0 },
    { "mv", FMT_MV, INSN_ADDI },
    { "ret", FMT_RET, 0 },
    { "fail", FMT_FAIL, 0 },
    { "call", FMT_CALL, 0 },
};

/* --- Registers --- */

static bool reg(struct fasm *as, uint8_t *out)
{
    struct fasm_token t = fasm_ident(as);

    if (fasm_token_is(t, "zero")) {
        *out = REG_ZERO;
        return true;
    }
    if (t.len == 2 && t.s[0] == 'a' && t.s[1] >= '0' && t.s[1] <= '6') {
        *out = (uint8_t)(10 + t.s[1] - '0');
        return true;
    }
    if (t.len == 2 && t.s[0] == 't' && t.s[1] >= '0' && t.s[1] <= '6') {
        *out = (uint8_t)(t.s[1] <= '2' ? 5 + t.s[1] - '0' : 28 + t.s[1] - '3');
        return true;
    }
    if (fasm_token_is(t, "a7")) {
        return FASM_FAIL(as, FASM_E_REG, FASM_TOKEN_FMT " is reserved, use only a0-a6 or t0-t6", FASM_TOKEN_ARG(t));
    }
    if (t.len == 0) {
        return FASM_FAIL(as, FASM_E_SYNTAX, "expected a register here. Put a number into one with li before");
    }
    return FASM_FAIL(as, FASM_E_REG, "'" FASM_TOKEN_FMT "' does not exist here, use only a0-a6 or "
        "t0-t6", FASM_TOKEN_ARG(t));
}

/* Whether the next operand looks like one */
static bool is_reg(struct fasm *as)
{
    const char *start = as->p;
    struct fasm_token t = fasm_ident(as);

    as->p = start;
    return t.len == 2 && (t.s[0] == 'a' || t.s[0] == 't') && t.s[1] >= '0' && t.s[1] <= '6';
}

static bool src_reg(struct fasm *as, uint8_t *out)
{
    struct fasm_token name;

    fasm_accept(as, ' '); /* skips spaces */
    name.s = as->p;
    if (!reg(as, out)) {
        return false;
    }
    name.len = (size_t)(as->p - name.s);
    if (*out >= REG_A0 && *out < REG_A0 + FASM_MAX_ARGS && (as->init & (1U << *out)) == 0) {
        /* Not written before: an argument of this function */
        if (*out - REG_A0 >= as->num_args) {
            as->num_args = (uint8_t)(*out - REG_A0 + 1);
        }
        return true;
    }
    return fasm_check_read(as, *out, name);
}

/* The last operand of an instruction without a form for numbers */
static bool only_reg(struct fasm *as, const struct insn *in, uint8_t *out)
{
    const char *p;
    int64_t value;

    fasm_accept(as, ' '); /* skips spaces */
    p = as->p;
    if (p < as->end && (*p == '-' || (*p >= '0' && *p <= '9'))) {
        return fasm_number(as, &value) && FASM_FAIL(as, FASM_E_SYNTAX, "%s takes only registers: before it, li t1, %lld, "
            "and here t1 instead of %lld", in->name, (long long)value, (long long)value);
    }
    return src_reg(as, out);
}

static bool dst_reg(struct fasm *as, uint8_t *out)
{
    if (!reg(as, out)) {
        return false;
    }
    if (*out == REG_ZERO) {
        return FASM_FAIL(as, FASM_E_REG, "zero cannot be written");
    }
    return true;
}

/* --- Encoding --- */

static uint32_t enc_i(uint32_t base, uint32_t rd, uint32_t rs1, int32_t value)
{
    return base | (rd << 7) | (rs1 << 15) | ((uint32_t)value << 20);
}

static uint32_t enc_s(uint32_t base, uint32_t rs1, uint32_t rs2, int32_t value)
{
    uint32_t v = (uint32_t)value;

    return base | ((v & 0x1F) << 7) | (rs1 << 15) | (rs2 << 20) | (((v >> 5) & 0x7F) << 25);
}

static uint32_t enc_b_offset(uint32_t off)
{
    return (((off >> 11) & 0x1) << 7) | (((off >> 1) & 0xF) << 8) | (((off >> 5) & 0x3F) << 25)
        | (((off >> 12) & 0x1) << 31);
}

static uint32_t enc_j_offset(uint32_t off)
{
    return (((off >> 12) & 0xFF) << 12) | (((off >> 11) & 0x1) << 20)
        | (((off >> 1) & 0x3FF) << 21) | (((off >> 20) & 0x1) << 31);
}

/* lui + a sign-extended 12-bit low part: the high part must be rounded */
static uint32_t hi20(uint32_t v)
{
    return (v + 0x800) & 0xFFFFF000U;
}

static int32_t lo12(uint32_t v)
{
    int32_t lo = (int32_t)(v & 0xFFF);

    return lo >= 0x800 ? lo - 0x1000 : lo;
}

static bool emit_li(struct fasm *as, uint8_t rd, uint32_t v)
{
    uint32_t hi = hi20(v);
    int32_t lo = lo12(v);

    if (hi == 0) {
        return fasm_emit(as, enc_i(INSN_ADDI, rd, REG_ZERO, lo));
    }
    return fasm_emit(as, INSN_LUI | ((uint32_t)rd << 7) | hi)
        && (lo == 0 || fasm_emit(as, enc_i(INSN_ADDI, rd, rd, lo)));
}

const uint32_t isa_zero_regs = 1U << REG_ZERO;

void isa_patch_jump(uint32_t *word, int32_t distance)
{
    uint32_t off = (uint32_t)distance;

    *word |= (*word & 0x7F) == INSN_JAL ? enc_j_offset(off) : enc_b_offset(off);
}

/* Divisions take much longer than everything else */
uint32_t isa_cost(uint32_t word)
{
    return (word & 0xFE00407FU) == OP(0x01, 4) ? 10 : 1;
}

bool isa_emit_loop_check(struct fasm *as, uint32_t cost)
{
    cost += 4; /* these and the jump */
    return fasm_emit(as, enc_i(INSN_ADDI, REG_S5, REG_S5, -(int32_t)cost))
        && fasm_emit(as, BR(5) | (REG_S5 << 15) | enc_b_offset(8)) /* bgez: skip the next one */
        && fasm_emit(as, enc_i(INSN_JALR, REG_ZERO, REG_S6, 0));
}

static bool load_store(struct fasm *as, bool store)
{
    int32_t offset;
    uint8_t r;

    if (!(store ? src_reg(as, &r) : dst_reg(as, &r)) || !fasm_expect(as, ',')
        || !fasm_memory(as, store, &offset)) {
        return false;
    }
    if (store) {
        return fasm_emit(as, enc_s(INSN_SW, REG_S2, r, offset));
    }
    fasm_set_unknown(as, r);
    return fasm_emit(as, enc_i(INSN_LW, r, REG_S2, offset));
}

/* --- Instructions --- */

/* As GNU as, "add t0, t1, 5" means addi. Returns in itself if the next operand is not a number
 * or there is no such instruction.
 */
static const struct insn *immediate_form(const struct fasm *as, const struct insn *in)
{
    const char *p = as->p;

    while (p < as->end && (*p == ' ' || *p == '\t')) {
        p++;
    }
    if (p == as->end || (*p != '-' && (*p < '0' || *p > '9'))) {
        return in;
    }
    for (size_t i = 0; i < ARRAY_LEN(insns); i++) {
        if ((insns[i].fmt == FMT_I || insns[i].fmt == FMT_SHIFT)
            && insns[i].base == (in->base ^ OP(0, 0) ^ OPI(0, 0))) {
            return &insns[i];
        }
    }
    return in;
}

bool isa_instruction(struct fasm *as, struct fasm_token t)
{
    const struct insn *in = NULL;
    uint8_t rd, rs1, rs2;
    int32_t value;
    int64_t wide;
    uint32_t index;

    for (size_t i = 0; i < ARRAY_LEN(insns); i++) {
        if (fasm_token_is(t, insns[i].name)) {
            in = &insns[i];
            break;
        }
    }
    if (in == NULL) {
        return FASM_FAIL(as, FASM_E_INSN, "unsupported instruction '" FASM_TOKEN_FMT "'", FASM_TOKEN_ARG(t));
    }

    switch (in->fmt) {
    case FMT_R:
    case FMT_I:
    case FMT_SHIFT:
        if (!dst_reg(as, &rd) || !fasm_expect(as, ',') || !src_reg(as, &rs1) || !fasm_expect(as, ',')) {
            return false;
        }
        if (in->fmt == FMT_R) {
            in = immediate_form(as, in);
        }
        if (in->fmt == FMT_R) {
            if (!only_reg(as, in, &rs2)) {
                return false;
            }
            fasm_set_unknown(as, rd);
            return fasm_emit(as,
                in->base | ((uint32_t)rd << 7) | ((uint32_t)rs1 << 15) | ((uint32_t)rs2 << 20));
        }
        if (!(in->fmt == FMT_I ? fasm_imm(as, -2048, 2047, &value) : fasm_imm(as, 0, 31, &value))) {
            return false;
        }
        fasm_set_unknown(as, rd);
        return fasm_emit(as, enc_i(in->base, rd, rs1, value));

    case FMT_LOAD:
        return load_store(as, false);

    case FMT_STORE:
        return load_store(as, true);

    case FMT_BRANCH:
        return src_reg(as, &rs1) && fasm_expect(as, ',') && only_reg(as, in, &rs2) && fasm_expect(as, ',')
            && fasm_jump(as, in->base | ((uint32_t)rs1 << 15) | ((uint32_t)rs2 << 20));

    case FMT_BRANCH_SWAP:
        return src_reg(as, &rs2) && fasm_expect(as, ',') && only_reg(as, in, &rs1)
            && fasm_expect(as, ',')
            && fasm_jump(as, in->base | ((uint32_t)rs1 << 15) | ((uint32_t)rs2 << 20));

    case FMT_BRANCH_ZERO:
        return src_reg(as, &rs1) && fasm_expect(as, ',')
            && fasm_jump(as, in->base | ((uint32_t)rs1 << 15));

    case FMT_BRANCH_ZERO_SWAP:
        return src_reg(as, &rs2) && fasm_expect(as, ',')
            && fasm_jump(as, in->base | ((uint32_t)rs2 << 20));

    case FMT_J:
        if (!fasm_jump(as, in->base)) {
            return false;
        }
        fasm_terminate(as);
        return true;

    case FMT_LI:
        if (!dst_reg(as, &rd) || !fasm_expect(as, ',')) {
            return false;
        }
        if (is_reg(as)) {
            return FASM_FAIL(as, FASM_E_SYNTAX, "li is only for numbers and pins, to copy a register use mv");
        }
        if (!fasm_value(as, &wide)) {
            return false;
        }
        fasm_set_const(as, rd, (uint32_t)wide);
        return emit_li(as, rd, (uint32_t)wide);

    case FMT_MV:
        if (!dst_reg(as, &rd) || !fasm_expect(as, ',') || !src_reg(as, &rs1)) {
            return false;
        }
        fasm_set_unknown(as, rd);
        return fasm_emit(as, enc_i(in->base, rd, rs1, 0));

    case FMT_RET:
    case FMT_FAIL:
        value = 0;
        if (in->fmt == FMT_FAIL && !fasm_imm(as, 1, 255, &value)) {
            return false;
        }
        if (!fasm_emit(as, enc_i(INSN_ADDI, REG_A7, REG_ZERO, value))
            || !fasm_emit(as, enc_i(INSN_JALR, REG_ZERO, REG_S3, 0))) {
            return false;
        }
        fasm_terminate(as);
        return true;

    case FMT_CALL:
        return fasm_call(as, REG_A0, &index)
            && fasm_emit(as, enc_i(INSN_ADDI, REG_A7, REG_ZERO, (int32_t)index))
            && fasm_emit(as, enc_i(INSN_JALR, REG_RA, REG_S4, 0));

    default:
        return FASM_FAIL(as, FASM_E_INSN, "unsupported instruction");
    }
}
