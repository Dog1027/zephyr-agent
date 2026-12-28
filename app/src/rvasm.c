/* Checked assembler for the RV32IM subset described in README.md.
 *
 * Single pass: jumps only go forward, so every jump is patched when its label
 * is defined, and all paths into a label are known by then. That also makes the
 * "written before read" check exact without a separate data-flow pass.
 */
#include "rvasm.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define BIT32(n)     ((uint32_t)1 << (n))

enum {
    REG_ZERO = 0,
    REG_A0 = 10, /* reserved: ctx pointer, then return value */
    REG_A7 = 17, /* reserved: address scratch register. LLMs like to use t6, but rarely a7 */
};

enum format {
    FMT_R, /* rd, rs1, rs2 */
    FMT_I, /* rd, rs1, imm */
    FMT_SHIFT, /* rd, rs1, 0-31 */
    FMT_LOAD, /* rd, name */
    FMT_STORE, /* rs, name */
    FMT_BRANCH, /* rs1, rs2, label */
    FMT_J, /* label */
    FMT_LI, /* rd, imm */
    FMT_MV, /* rd, rs */
    FMT_RET,
    FMT_FAIL, /* 1-255 */
};

struct insn {
    char name[6];
    uint8_t fmt;
    uint32_t base; /* opcode, funct3 and funct7 */
};

#define OP(f7, f3)  (((uint32_t)(f7) << 25) | ((uint32_t)(f3) << 12) | 0x33U)
#define OPI(f7, f3) (((uint32_t)(f7) << 25) | ((uint32_t)(f3) << 12) | 0x13U)
#define BR(f3)      (((uint32_t)(f3) << 12) | 0x63U)

#define INSN_ADDI 0x00000013U
#define INSN_LUI  0x00000037U
#define INSN_LW   0x00002003U
#define INSN_SW   0x00002023U
#define INSN_JAL  0x0000006FU
#define INSN_RET  0x00008067U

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
    { "j", FMT_J, INSN_JAL },
    { "li", FMT_LI, 0 },
    { "mv", FMT_MV, INSN_ADDI },
    { "ret", FMT_RET, 0 },
    { "fail", FMT_FAIL, 0 },
};

/* A piece of the source line */
struct token {
    const char *s;
    size_t len;
};

#define TOK_FMT    "%.*s"
#define TOK_ARG(t) ((int)((t).len > 32 ? 32 : (t).len)), (t).s

const char *rvasm_err_name(enum rvasm_err err)
{
    static const char *const names[] = {
        [RVASM_OK] = "OK",
        [RVASM_E_SYNTAX] = "SYNTAX",
        [RVASM_E_DIRECTIVE] = "DIRECTIVE",
        [RVASM_E_INSN] = "INSN",
        [RVASM_E_REG] = "REG",
        [RVASM_E_NAME] = "NAME",
        [RVASM_E_PERM] = "PERM",
        [RVASM_E_RANGE] = "RANGE",
        [RVASM_E_LABEL] = "LABEL",
        [RVASM_E_BACKWARD] = "BACKWARD",
        [RVASM_E_NO_RET] = "NO_RET",
        [RVASM_E_UNINIT] = "UNINIT",
        [RVASM_E_REG_MASK] = "REG_MASK",
        [RVASM_E_GPIO_BUSY] = "GPIO_BUSY",
        [RVASM_E_TOO_LARGE] = "TOO_LARGE",
    };

    return (size_t)err < ARRAY_LEN(names) ? names[err] : "UNKNOWN";
}

/* Records the first error only. Always returns false. */
__attribute__((format(printf, 4, 5))) static bool fail_at(struct rvasm *as, unsigned int line,
    enum rvasm_err err, const char *fmt, ...)
{
    va_list ap;

    if (as->err != RVASM_OK) {
        return false;
    }

    as->err = err;
    as->err_line = line;

    va_start(ap, fmt);
    vsnprintf(as->err_msg, sizeof(as->err_msg), fmt, ap);
    va_end(ap);

    /* The message may quote the source: keep it to one line of plain ASCII
     * without double quotes, so it cannot break the serial protocol.
     */
    for (char *c = as->err_msg; *c != '\0'; c++) {
        if (*c == '"') {
            *c = '\'';
        }
        else if (*c < 0x20 || *c > 0x7E) {
            *c = '?';
        }
    }

    return false;
}

#define FAIL(as, err, ...) fail_at((as), (as)->line, (err), __VA_ARGS__)

/* --- Lexer: works on the current line, as->p up to as->end --- */

static bool is_alpha(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '.';
}

static bool is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static void skip_space(struct rvasm *as)
{
    while (as->p < as->end && (*as->p == ' ' || *as->p == '\t')) {
        as->p++;
    }
}

static bool at_end(struct rvasm *as)
{
    skip_space(as);
    return as->p == as->end;
}

static bool accept(struct rvasm *as, char c)
{
    skip_space(as);
    if (as->p < as->end && *as->p == c) {
        as->p++;
        return true;
    }
    return false;
}

static bool expect(struct rvasm *as, char c)
{
    return accept(as, c) || FAIL(as, RVASM_E_SYNTAX, "expected '%c'", c);
}

/* Identifier; empty token if there is none */
static struct token ident(struct rvasm *as)
{
    struct token t;

    skip_space(as);
    t.s = as->p;
    if (as->p < as->end && is_alpha(*as->p)) {
        while (as->p < as->end && (is_alpha(*as->p) || is_digit(*as->p))) {
            as->p++;
        }
    }
    t.len = (size_t)(as->p - t.s);
    return t;
}

static bool tok_is(struct token t, const char *s)
{
    return strlen(s) == t.len && memcmp(t.s, s, t.len) == 0;
}

/* Decimal or 0x hexadecimal, optionally negative: -2^31 to 2^32-1 */
static bool number(struct rvasm *as, int64_t *out)
{
    bool neg = accept(as, '-');
    unsigned int base = 10;
    uint64_t v = 0;
    size_t digits = 0;

    skip_space(as);
    if (as->end - as->p > 2 && as->p[0] == '0' && (as->p[1] == 'x' || as->p[1] == 'X')) {
        base = 16;
        as->p += 2;
    }

    for (; as->p < as->end; as->p++, digits++) {
        char c = *as->p;
        unsigned int d;

        if (is_digit(c)) {
            d = (unsigned int)(c - '0');
        }
        else if (base == 16 && c >= 'a' && c <= 'f') {
            d = (unsigned int)(c - 'a') + 10;
        }
        else if (base == 16 && c >= 'A' && c <= 'F') {
            d = (unsigned int)(c - 'A') + 10;
        }
        else {
            break;
        }

        v = v * base + d;
        if (v > UINT32_MAX) {
            return FAIL(as, RVASM_E_RANGE, "number does not fit in 32 bits");
        }
    }

    if (digits == 0 || (as->p < as->end && is_alpha(*as->p))) {
        return FAIL(as, RVASM_E_SYNTAX, "expected a number");
    }
    if (neg && v > (uint64_t)INT32_MAX + 1) {
        return FAIL(as, RVASM_E_RANGE, "number does not fit in 32 bits");
    }

    *out = neg ? -(int64_t)v : (int64_t)v;
    return true;
}

static bool imm(struct rvasm *as, int32_t min, int32_t max, int32_t *out)
{
    int64_t v;

    if (!number(as, &v)) {
        return false;
    }
    if (v < min || v > max) {
        return FAIL(as, RVASM_E_RANGE, "%lld is outside %ld to %ld", (long long)v, (long)min,
            (long)max);
    }
    *out = (int32_t)v;
    return true;
}

/* --- Registers --- */

static bool reg(struct rvasm *as, uint8_t *out)
{
    struct token t = ident(as);

    if (tok_is(t, "zero")) {
        *out = REG_ZERO;
        return true;
    }
    if (t.len == 2 && t.s[0] == 'a' && t.s[1] >= '1' && t.s[1] <= '6') {
        *out = (uint8_t)(10 + t.s[1] - '0');
        return true;
    }
    if (t.len == 2 && t.s[0] == 't' && t.s[1] >= '0' && t.s[1] <= '6') {
        *out = (uint8_t)(t.s[1] <= '2' ? 5 + t.s[1] - '0' : 28 + t.s[1] - '3');
        return true;
    }
    if (tok_is(t, "a0") || tok_is(t, "a7")) {
        return FAIL(as, RVASM_E_REG, TOK_FMT " is reserved, use a1-a6 or t0-t6", TOK_ARG(t));
    }
    if (t.len == 0) {
        return FAIL(as, RVASM_E_SYNTAX, "expected a register");
    }
    return FAIL(as, RVASM_E_REG, "'" TOK_FMT "' is not usable, use a1-a6 or t0-t6", TOK_ARG(t));
}

static bool src_reg(struct rvasm *as, uint8_t *out)
{
    const char *start;

    skip_space(as);
    start = as->p;
    if (!reg(as, out)) {
        return false;
    }
    if ((as->init & BIT32(*out)) == 0) {
        return FAIL(as, RVASM_E_UNINIT, "%.2s may be read before it is written", start);
    }
    return true;
}

static bool dst_reg(struct rvasm *as, uint8_t *out)
{
    if (!reg(as, out)) {
        return false;
    }
    if (*out == REG_ZERO) {
        return FAIL(as, RVASM_E_REG, "zero cannot be written");
    }
    return true;
}

/* Must be called after the source operands have been read */
static void mark_written(struct rvasm *as, uint8_t rd)
{
    as->init |= BIT32(rd);
    as->known &= ~BIT32(rd);
}

/* --- Code generation --- */

static bool emit(struct rvasm *as, uint32_t word)
{
    if (as->num_words >= RVASM_MAX_WORDS) {
        return FAIL(as, RVASM_E_TOO_LARGE, "more than %d instructions", RVASM_MAX_WORDS);
    }
    as->code[as->num_words++] = word;
    return true;
}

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

static bool emit_li(struct rvasm *as, uint8_t rd, uint32_t v)
{
    uint32_t hi = hi20(v);
    int32_t lo = lo12(v);

    if (hi == 0) {
        return emit(as, enc_i(INSN_ADDI, rd, REG_ZERO, lo));
    }
    return emit(as, INSN_LUI | ((uint32_t)rd << 7) | hi)
        && (lo == 0 || emit(as, enc_i(INSN_ADDI, rd, rd, lo)));
}

/* --- Labels --- */

static bool find_label(struct rvasm *as, struct token t, size_t *out)
{
    for (size_t i = 0; i < as->num_labels; i++) {
        if (as->labels[i].len == t.len && memcmp(as->labels[i].name, t.s, t.len) == 0) {
            *out = i;
            return true;
        }
    }

    if (t.len > RVASM_MAX_NAME) {
        return FAIL(as, RVASM_E_LABEL, "label is longer than %d characters", RVASM_MAX_NAME);
    }
    if (as->num_labels == RVASM_MAX_LABELS) {
        return FAIL(as, RVASM_E_LABEL, "more than %d labels", RVASM_MAX_LABELS);
    }

    *out = as->num_labels++;
    as->labels[*out].name = t.s;
    as->labels[*out].len = (uint8_t)t.len;
    as->labels[*out].defined = false;
    as->labels[*out].line = as->line;
    as->labels[*out].init = UINT32_MAX;
    return true;
}

static bool define_label(struct rvasm *as, struct token t)
{
    size_t idx;

    if (as->name[0] == '\0') {
        return FAIL(as, RVASM_E_DIRECTIVE, ".func must come first");
    }
    if (!find_label(as, t, &idx)) {
        return false;
    }
    if (as->labels[idx].defined) {
        return FAIL(as, RVASM_E_LABEL, "label '" TOK_FMT "' is defined twice", TOK_ARG(t));
    }
    as->labels[idx].defined = true;

    for (size_t i = 0; i < as->num_fixups; i++) {
        uint32_t *word = &as->code[as->fixups[i].word];
        uint32_t off;

        if (!as->fixups[i].pending || as->fixups[i].label != idx) {
            continue;
        }
        off = (uint32_t)(as->num_words - as->fixups[i].word) * 4;
        *word |= (*word & 0x7F) == INSN_JAL ? enc_j_offset(off) : enc_b_offset(off);
        as->fixups[i].pending = false;
    }

    /* After ret/fail/j, init is all ones, so it does not affect the result. */
    as->init &= as->labels[idx].init;
    as->known = BIT32(REG_ZERO);
    as->terminated = false;
    return true;
}

static bool emit_jump(struct rvasm *as, uint32_t word)
{
    struct token t = ident(as);
    size_t idx;

    if (t.len == 0) {
        return FAIL(as, RVASM_E_SYNTAX, "expected a label");
    }
    if (!find_label(as, t, &idx)) {
        return false;
    }
    if (as->labels[idx].defined) {
        return FAIL(as, RVASM_E_BACKWARD, "jump back to '" TOK_FMT "', loops are not allowed",
            TOK_ARG(t));
    }
    if (!emit(as, word)) {
        return false;
    }

    as->labels[idx].init &= as->init;
    /* One fixup per emitted word at most, so this cannot overflow. */
    as->fixups[as->num_fixups].word = (uint8_t)(as->num_words - 1);
    as->fixups[as->num_fixups].label = (uint8_t)idx;
    as->fixups[as->num_fixups].pending = true;
    as->num_fixups++;
    return true;
}

/* Nothing after ret/fail/j is reached except through a label. */
static void terminate(struct rvasm *as)
{
    as->terminated = true;
    as->init = UINT32_MAX;
    as->known = BIT32(REG_ZERO);
}

/* --- Named memory: the only way to form an address --- */

static bool lookup(struct rvasm *as, bool *is_reg, size_t *index)
{
    const struct rvasm_env *env = as->env;
    struct token t = ident(as);

    if (t.len == 0) {
        return FAIL(as, RVASM_E_SYNTAX, "expected ctx.<field> or a register name, not an address");
    }

    if (t.len > 4 && memcmp(t.s, "ctx.", 4) == 0) {
        struct token field = { t.s + 4, t.len - 4 };

        for (size_t i = 0; i < env->num_fields; i++) {
            if (tok_is(field, env->fields[i].name)) {
                *is_reg = false;
                *index = i;
                return true;
            }
        }
    }
    else {
        for (size_t i = 0; i < env->num_regs; i++) {
            if (tok_is(t, env->regs[i].name)) {
                *is_reg = true;
                *index = i;
                return true;
            }
        }
    }

    return FAIL(as, RVASM_E_NAME, "unknown name '" TOK_FMT "'", TOK_ARG(t));
}

static const char *entry_name(const struct rvasm *as, bool is_reg, size_t index)
{
    return is_reg ? as->env->regs[index].name : as->env->fields[index].name;
}

static uint8_t entry_perm(const struct rvasm *as, bool is_reg, size_t index)
{
    return is_reg ? as->env->regs[index].perm : as->env->fields[index].perm;
}

static bool check_write(struct rvasm *as, const struct rvasm_reg *r, uint8_t rs)
{
    bool gpio = r->kind == RVASM_REG_GPIO_SET || r->kind == RVASM_REG_GPIO_CLEAR;
    uint32_t v = as->value[rs];
    uint32_t bad;

    if (r->write_mask == UINT32_MAX && !gpio) {
        return true;
    }
    if ((as->known & BIT32(rs)) == 0) {
        return FAIL(as, RVASM_E_REG_MASK, "%s: value must be set by li after the last label",
            r->name);
    }

    bad = v & ~r->write_mask;
    if (bad != 0) {
        return FAIL(as, RVASM_E_REG_MASK, "%s: bit %d not allowed", r->name, __builtin_ctz(bad));
    }

    if (gpio) {
        bad = v & as->env->gpio_busy;
        if (bad != 0) {
            return FAIL(as, RVASM_E_GPIO_BUSY, "GPIO%d is used by another function",
                __builtin_ctz(bad));
        }
        as->gpio_used |= v;
    }
    return true;
}

static bool load_store(struct rvasm *as, bool store)
{
    uint32_t base = store ? INSN_SW : INSN_LW;
    uint32_t addr_reg = REG_A0;
    int32_t offset;
    uint8_t r;
    bool is_reg;
    size_t index;

    if (!(store ? src_reg(as, &r) : dst_reg(as, &r)) || !expect(as, ',')
        || !lookup(as, &is_reg, &index)) {
        return false;
    }
    if ((entry_perm(as, is_reg, index) & (store ? RVASM_W : RVASM_R)) == 0) {
        return FAIL(as, RVASM_E_PERM, "%s cannot be %s", entry_name(as, is_reg, index),
            store ? "written" : "read");
    }

    if (is_reg) {
        const struct rvasm_reg *hw = &as->env->regs[index];

        if (store && !check_write(as, hw, r)) {
            return false;
        }
        if (!emit(as, INSN_LUI | ((uint32_t)REG_A7 << 7) | hi20(hw->addr))) {
            return false;
        }
        addr_reg = REG_A7;
        offset = lo12(hw->addr);
    }
    else {
        offset = as->env->fields[index].offset;
    }

    if (store) {
        return emit(as, enc_s(base, addr_reg, r, offset));
    }
    mark_written(as, r);
    return emit(as, enc_i(base, r, addr_reg, offset));
}

/* --- Statements --- */

static bool instruction(struct rvasm *as, struct token t)
{
    const struct insn *in = NULL;
    uint8_t rd, rs1, rs2;
    int32_t value;
    int64_t wide;

    for (size_t i = 0; i < ARRAY_LEN(insns); i++) {
        if (tok_is(t, insns[i].name)) {
            in = &insns[i];
            break;
        }
    }
    if (in == NULL) {
        return FAIL(as, RVASM_E_INSN, "unsupported instruction '" TOK_FMT "'", TOK_ARG(t));
    }
    if (as->name[0] == '\0' || !as->has_period) {
        return FAIL(as, RVASM_E_DIRECTIVE, ".func and .period must come first");
    }

    as->terminated = false;

    switch (in->fmt) {
    case FMT_R:
        if (!dst_reg(as, &rd) || !expect(as, ',') || !src_reg(as, &rs1) || !expect(as, ',')
            || !src_reg(as, &rs2)) {
            return false;
        }
        mark_written(as, rd);
        return emit(as,
            in->base | ((uint32_t)rd << 7) | ((uint32_t)rs1 << 15) | ((uint32_t)rs2 << 20));

    case FMT_I:
    case FMT_SHIFT:
        if (!dst_reg(as, &rd) || !expect(as, ',') || !src_reg(as, &rs1) || !expect(as, ',')
            || !(in->fmt == FMT_I ? imm(as, -2048, 2047, &value) : imm(as, 0, 31, &value))) {
            return false;
        }
        mark_written(as, rd);
        return emit(as, enc_i(in->base, rd, rs1, value));

    case FMT_LOAD:
        return load_store(as, false);

    case FMT_STORE:
        return load_store(as, true);

    case FMT_BRANCH:
        return src_reg(as, &rs1) && expect(as, ',') && src_reg(as, &rs2) && expect(as, ',')
            && emit_jump(as, in->base | ((uint32_t)rs1 << 15) | ((uint32_t)rs2 << 20));

    case FMT_J:
        if (!emit_jump(as, in->base)) {
            return false;
        }
        terminate(as);
        return true;

    case FMT_LI:
        if (!dst_reg(as, &rd) || !expect(as, ',') || !number(as, &wide)) {
            return false;
        }
        mark_written(as, rd);
        as->known |= BIT32(rd);
        as->value[rd] = (uint32_t)wide;
        return emit_li(as, rd, (uint32_t)wide);

    case FMT_MV:
        if (!dst_reg(as, &rd) || !expect(as, ',') || !src_reg(as, &rs1)) {
            return false;
        }
        mark_written(as, rd);
        return emit(as, enc_i(in->base, rd, rs1, 0));

    case FMT_RET:
    case FMT_FAIL:
        value = 0;
        if (in->fmt == FMT_FAIL && !imm(as, 1, 255, &value)) {
            return false;
        }
        if (!emit(as, enc_i(INSN_ADDI, REG_A0, REG_ZERO, value)) || !emit(as, INSN_RET)) {
            return false;
        }
        terminate(as);
        return true;

    default:
        return FAIL(as, RVASM_E_INSN, "unsupported instruction");
    }
}

static struct rvasm_assign *new_assign(struct rvasm *as, enum rvasm_name_kind kind, size_t index,
    uint32_t value)
{
    struct rvasm_assign *a;

    if (as->num_assigns == RVASM_MAX_ASSIGNS) {
        FAIL(as, RVASM_E_TOO_LARGE, "more than %d values in .test lines", RVASM_MAX_ASSIGNS);
        return NULL;
    }
    a = &as->assigns[as->num_assigns++];
    a->value = value;
    a->index = (uint8_t)index;
    a->kind = (uint8_t)kind;
    return a;
}

/* ctx.<field>=<n> or GPIO_IN=<n> */
static bool test_input(struct rvasm *as)
{
    bool is_reg;
    size_t index;
    int64_t v;

    if (!lookup(as, &is_reg, &index)) {
        return false;
    }
    if ((entry_perm(as, is_reg, index) & RVASM_R) == 0
        || (is_reg && as->env->regs[index].kind != RVASM_REG_GPIO_IN)) {
        return FAIL(as, RVASM_E_PERM, "%s is not an input", entry_name(as, is_reg, index));
    }
    return expect(as, '=') && number(as, &v)
        && new_assign(as, is_reg ? RVASM_NAME_REG : RVASM_NAME_FIELD, index, (uint32_t)v) != NULL;
}

/* <pin>=on|off or ctx.s<n>=<n> */
static bool test_output(struct rvasm *as)
{
    const char *start = as->p;
    struct token t = ident(as);
    bool is_reg;
    size_t index;
    int64_t v;

    for (size_t i = 0; i < as->env->num_pins; i++) {
        if (tok_is(t, as->env->pins[i].name)) {
            if (!expect(as, '=')) {
                return false;
            }
            t = ident(as);
            if (!tok_is(t, "on") && !tok_is(t, "off")) {
                return FAIL(as, RVASM_E_SYNTAX, "a pin is on or off");
            }
            return new_assign(as, RVASM_NAME_PIN, i, tok_is(t, "on")) != NULL;
        }
    }

    as->p = start;
    if (!lookup(as, &is_reg, &index)) {
        return false;
    }
    if (is_reg || (entry_perm(as, is_reg, index) & RVASM_W) == 0) {
        return FAIL(as, RVASM_E_PERM, "%s is not an output, use <pin>=on|off or ctx.s0=<n>",
            entry_name(as, is_reg, index));
    }
    return expect(as, '=') && number(as, &v)
        && new_assign(as, RVASM_NAME_FIELD, index, (uint32_t)v) != NULL;
}

/* .test ctx.temp=70 x3 -> led=on */
static bool directive_test(struct rvasm *as)
{
    struct rvasm_test *test;

    if (as->num_tests == RVASM_MAX_TESTS) {
        return FAIL(as, RVASM_E_TOO_LARGE, "more than %d .test lines", RVASM_MAX_TESTS);
    }

    test = &as->tests[as->num_tests];
    test->line = (uint16_t)as->line;
    test->first = (uint8_t)as->num_assigns;
    test->calls = 1;
    while (!at_end(as) && *as->p != '-') {
        if (as->p + 1 < as->end && *as->p == 'x' && is_digit(as->p[1])) {
            int32_t calls;

            as->p++;
            if (!imm(as, 1, RVASM_MAX_CALLS, &calls)) {
                return false;
            }
            test->calls = (uint16_t)calls;
            break;
        }
        if (!test_input(as)) {
            return false;
        }
        test->num_inputs++;
    }
    as->num_calls += test->calls;
    if (as->num_calls > RVASM_MAX_CALLS) {
        return FAIL(as, RVASM_E_TOO_LARGE, "more than %d calls in .test lines", RVASM_MAX_CALLS);
    }
    if (!accept(as, '-') || !accept(as, '>') || at_end(as)) {
        return FAIL(as, RVASM_E_SYNTAX, "write tests like: .test ctx.temp=31 x3 -> led=on");
    }
    while (!at_end(as)) {
        if (!test_output(as)) {
            return false;
        }
        test->num_expected++;
    }
    as->num_tests++;
    return true;
}

static bool directive(struct rvasm *as, struct token t)
{
    if (tok_is(t, ".func")) {
        struct token name = ident(as);

        if (as->name[0] != '\0') {
            return FAIL(as, RVASM_E_DIRECTIVE, ".func is given twice");
        }
        if (name.len == 0 || name.len > RVASM_MAX_NAME || memchr(name.s, '.', name.len) != NULL) {
            return FAIL(as, RVASM_E_DIRECTIVE,
                "function name must be 1-%d letters, digits or underscores", RVASM_MAX_NAME);
        }
        memcpy(as->name, name.s, name.len);
        as->name[name.len] = '\0';
        return true;
    }

    if (as->name[0] == '\0') {
        return FAIL(as, RVASM_E_DIRECTIVE, ".func must come first");
    }

    if (tok_is(t, ".period")) {
        int32_t ms;

        if (as->has_period) {
            return FAIL(as, RVASM_E_DIRECTIVE, ".period is given twice");
        }
        if (!imm(as, RVASM_PERIOD_STEP, RVASM_PERIOD_MAX, &ms)) {
            return false;
        }
        if (ms % RVASM_PERIOD_STEP != 0) {
            return FAIL(as, RVASM_E_RANGE, "period must be a multiple of %d ms",
                RVASM_PERIOD_STEP);
        }
        as->period_ms = (uint32_t)ms;
        as->has_period = true;
        return true;
    }

    if (tok_is(t, ".test")) {
        return directive_test(as);
    }

    return FAIL(as, RVASM_E_DIRECTIVE, "unknown directive '" TOK_FMT "'", TOK_ARG(t));
}

static bool statement(struct rvasm *as)
{
    struct token t;

    if (at_end(as)) {
        return true;
    }

    t = ident(as);
    if (t.len == 0) {
        return FAIL(as, RVASM_E_SYNTAX, "expected an instruction, label or directive");
    }

    if (accept(as, ':')) {
        if (!define_label(as, t)) {
            return false;
        }
        if (at_end(as)) {
            return true;
        }
        t = ident(as);
        if (t.len == 0) {
            return FAIL(as, RVASM_E_SYNTAX, "expected an instruction after the label");
        }
    }

    if (!(t.s[0] == '.' ? directive(as, t) : instruction(as, t))) {
        return false;
    }
    return at_end(as) || FAIL(as, RVASM_E_SYNTAX, "unexpected text at the end of the line");
}

static bool finish(struct rvasm *as)
{
    if (as->name[0] == '\0' || !as->has_period) {
        return fail_at(as, 0, RVASM_E_DIRECTIVE, ".func or .period is missing");
    }
    for (size_t i = 0; i < as->num_labels; i++) {
        if (!as->labels[i].defined) {
            struct token t = { as->labels[i].name, as->labels[i].len };

            return fail_at(as, as->labels[i].line, RVASM_E_LABEL,
                "label '" TOK_FMT "' is not defined", TOK_ARG(t));
        }
    }
    if (!as->terminated) {
        return FAIL(as, RVASM_E_NO_RET, "the last instruction must be ret, fail or j");
    }
    return true;
}

enum rvasm_err rvasm_assemble(struct rvasm *as, const struct rvasm_env *env, const char *src,
    size_t len)
{
    const char *src_end = src + len;

    memset(as, 0, sizeof(*as));
    as->env = env;
    as->init = BIT32(REG_ZERO);
    as->known = BIT32(REG_ZERO);

    while (src < src_end) {
        const char *eol = memchr(src, '\n', (size_t)(src_end - src));
        const char *next = eol != NULL ? eol + 1 : src_end;
        const char *comment;

        if (eol == NULL) {
            eol = src_end;
        }
        comment = memchr(src, '#', (size_t)(eol - src));
        if (comment != NULL) {
            eol = comment;
        }
        else if (eol > src && eol[-1] == '\r') {
            eol--;
        }

        as->line++;
        as->p = src;
        as->end = eol;
        if (!statement(as)) {
            break;
        }
        src = next;
    }

    if (as->err == RVASM_OK) {
        finish(as);
    }
    if (as->err != RVASM_OK) {
        /* Never leave a partial program that could be run by mistake */
        memset(as->code, 0, sizeof(as->code));
        as->num_words = 0;
    }
    return as->err;
}
