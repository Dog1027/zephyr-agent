/* Checked assembler: everything that does not depend on the instruction set, which
 * is in src/isa/. The language is described in README.md.
 *
 * Single pass: jumps only go forward, so every jump is patched when its label
 * is defined, and all paths into a label are known by then. That also makes the
 * "written before read" check exact without a separate data-flow pass.
 */
#include "fasm_internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "isa.h"

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define BIT32(n) ((uint32_t)1 << (n))

const char *fasm_err_name(enum fasm_err err)
{
    static const char *const names[] = {
        [FASM_OK] = "OK",
        [FASM_E_SYNTAX] = "SYNTAX",
        [FASM_E_DIRECTIVE] = "DIRECTIVE",
        [FASM_E_INSN] = "INSN",
        [FASM_E_REG] = "REG",
        [FASM_E_NAME] = "NAME",
        [FASM_E_PERM] = "PERM",
        [FASM_E_RANGE] = "RANGE",
        [FASM_E_LABEL] = "LABEL",
        [FASM_E_BACKWARD] = "BACKWARD",
        [FASM_E_NO_RET] = "NO_RET",
        [FASM_E_UNINIT] = "UNINIT",
        [FASM_E_REG_MASK] = "REG_MASK",
        [FASM_E_GPIO_BUSY] = "GPIO_BUSY",
        [FASM_E_TOO_LARGE] = "TOO_LARGE",
    };

    return (size_t)err < ARRAY_LEN(names) ? names[err] : "UNKNOWN";
}

bool fasm_fail_at(struct fasm *as, unsigned int line,
    enum fasm_err err, const char *fmt, ...)
{
    va_list ap;

    if (as->err != FASM_OK) {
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

/* --- Lexer: works on the current line, as->p up to as->end --- */

static bool is_alpha(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '.';
}

static bool is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static void skip_space(struct fasm *as)
{
    while (as->p < as->end && (*as->p == ' ' || *as->p == '\t')) {
        as->p++;
    }
}

static bool at_end(struct fasm *as)
{
    skip_space(as);
    return as->p == as->end;
}

bool fasm_accept(struct fasm *as, char c)
{
    skip_space(as);
    if (as->p < as->end && *as->p == c) {
        as->p++;
        return true;
    }
    return false;
}

bool fasm_expect(struct fasm *as, char c)
{
    return fasm_accept(as, c) || FASM_FAIL(as, FASM_E_SYNTAX, "expected '%c'", c);
}

/* Identifier; empty token if there is none */
struct fasm_token fasm_ident(struct fasm *as)
{
    struct fasm_token t;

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

bool fasm_token_is(struct fasm_token t, const char *s)
{
    return strlen(s) == t.len && memcmp(t.s, s, t.len) == 0;
}

/* Decimal or 0x hexadecimal, optionally negative: -2^31 to 2^32-1 */
bool fasm_number(struct fasm *as, int64_t *out)
{
    bool neg = fasm_accept(as, '-');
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
            return FASM_FAIL(as, FASM_E_RANGE, "number does not fit in 32 bits");
        }
    }

    if (digits == 0 || (as->p < as->end && is_alpha(*as->p))) {
        return FASM_FAIL(as, FASM_E_SYNTAX, "expected a number");
    }
    if (neg && v > (uint64_t)INT32_MAX + 1) {
        return FASM_FAIL(as, FASM_E_RANGE, "number does not fit in 32 bits");
    }

    *out = neg ? -(int64_t)v : (int64_t)v;
    return true;
}

bool fasm_imm(struct fasm *as, int32_t min, int32_t max, int32_t *out)
{
    int64_t v;

    if (!fasm_number(as, &v)) {
        return false;
    }
    if (v < min || v > max) {
        return FASM_FAIL(as, FASM_E_RANGE, "%lld is outside %ld to %ld", (long long)v, (long)min,
            (long)max);
    }
    *out = (int32_t)v;
    return true;
}

/* --- What is known about the CPU registers --- */

void fasm_set_unknown(struct fasm *as, uint8_t rd)
{
    as->init |= BIT32(rd);
    as->known &= ~BIT32(rd);
}

void fasm_set_const(struct fasm *as, uint8_t r, uint32_t value)
{
    as->init |= BIT32(r);
    as->known |= BIT32(r);
    as->value[r] = value;
}

bool fasm_check_read(struct fasm *as, uint8_t r, struct fasm_token name)
{
    return (as->init & BIT32(r)) != 0
        || FASM_FAIL(as, FASM_E_UNINIT, FASM_TOKEN_FMT " may be read before it is written",
            FASM_TOKEN_ARG(name));
}

/* --- Code generation --- */

bool fasm_emit(struct fasm *as, uint32_t word)
{
    if (as->num_words >= FASM_MAX_WORDS) {
        return FASM_FAIL(as, FASM_E_TOO_LARGE, "more than %d instructions", FASM_MAX_WORDS);
    }
    as->code[as->num_words++] = word;
    return true;
}

/* --- Labels --- */

static bool find_label(struct fasm *as, struct fasm_token t, size_t *out)
{
    for (size_t i = 0; i < as->num_labels; i++) {
        if (as->labels[i].len == t.len && memcmp(as->labels[i].name, t.s, t.len) == 0) {
            *out = i;
            return true;
        }
    }

    if (t.len > FASM_MAX_NAME) {
        return FASM_FAIL(as, FASM_E_LABEL, "label is longer than %d characters", FASM_MAX_NAME);
    }
    if (as->num_labels == FASM_MAX_LABELS) {
        return FASM_FAIL(as, FASM_E_LABEL, "more than %d labels", FASM_MAX_LABELS);
    }

    *out = as->num_labels++;
    as->labels[*out].name = t.s;
    as->labels[*out].len = (uint8_t)t.len;
    as->labels[*out].defined = false;
    as->labels[*out].line = as->line;
    as->labels[*out].init = UINT32_MAX;
    return true;
}

static bool define_label(struct fasm *as, struct fasm_token t)
{
    size_t idx;

    if (as->name[0] == '\0') {
        return FASM_FAIL(as, FASM_E_DIRECTIVE, ".func must come first");
    }
    if (!find_label(as, t, &idx)) {
        return false;
    }
    if (as->labels[idx].defined) {
        return FASM_FAIL(as, FASM_E_LABEL, "label '" FASM_TOKEN_FMT "' is defined twice", FASM_TOKEN_ARG(t));
    }
    as->labels[idx].defined = true;

    for (size_t i = 0; i < as->num_fixups; i++) {
        if (!as->fixups[i].pending || as->fixups[i].label != idx) {
            continue;
        }
        isa_patch_jump(&as->code[as->fixups[i].word],
            (uint32_t)(as->num_words - as->fixups[i].word) * 4);
        as->fixups[i].pending = false;
    }

    /* After ret/fail/j, init is all ones, so it does not affect the result. */
    as->init &= as->labels[idx].init;
    as->known = isa_zero_regs;
    as->terminated = false;
    return true;
}

bool fasm_jump(struct fasm *as, uint32_t word)
{
    struct fasm_token t = fasm_ident(as);
    size_t idx;

    if (t.len == 0) {
        return FASM_FAIL(as, FASM_E_SYNTAX, "expected a label");
    }
    if (!find_label(as, t, &idx)) {
        return false;
    }
    if (as->labels[idx].defined) {
        return FASM_FAIL(as, FASM_E_BACKWARD, "jump back to '" FASM_TOKEN_FMT "', loops are not allowed",
            FASM_TOKEN_ARG(t));
    }
    if (!fasm_emit(as, word)) {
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
void fasm_terminate(struct fasm *as)
{
    as->terminated = true;
    as->init = UINT32_MAX;
    as->known = isa_zero_regs;
}

/* --- Named memory: the only way to form an address --- */

static bool lookup(struct fasm *as, bool *is_reg, size_t *index)
{
    const struct fasm_env *env = as->env;
    struct fasm_token t = fasm_ident(as);

    if (t.len == 0) {
        return FASM_FAIL(as, FASM_E_SYNTAX, "expected ctx.<field> or a register name, not an address");
    }

    if (t.len > 4 && memcmp(t.s, "ctx.", 4) == 0) {
        struct fasm_token field = { t.s + 4, t.len - 4 };

        for (size_t i = 0; i < env->num_fields; i++) {
            if (fasm_token_is(field, env->fields[i].name)) {
                *is_reg = false;
                *index = i;
                return true;
            }
        }
    }
    else {
        for (size_t i = 0; i < env->num_regs; i++) {
            if (fasm_token_is(t, env->regs[i].name)) {
                *is_reg = true;
                *index = i;
                return true;
            }
        }
    }

    return FASM_FAIL(as, FASM_E_NAME, "unknown name '" FASM_TOKEN_FMT "'", FASM_TOKEN_ARG(t));
}

static const char *entry_name(const struct fasm *as, bool is_reg, size_t index)
{
    return is_reg ? as->env->regs[index].name : as->env->fields[index].name;
}

static uint8_t entry_perm(const struct fasm *as, bool is_reg, size_t index)
{
    return is_reg ? as->env->regs[index].perm : as->env->fields[index].perm;
}

static bool check_write(struct fasm *as, const struct fasm_reg *r, uint8_t rs)
{
    bool gpio = r->kind == FASM_REG_GPIO_SET || r->kind == FASM_REG_GPIO_CLEAR;
    uint32_t v = as->value[rs];
    uint32_t bad;

    if (r->write_mask == UINT32_MAX && !gpio) {
        return true;
    }
    if ((as->known & BIT32(rs)) == 0) {
        return FASM_FAIL(as, FASM_E_REG_MASK, "%s: value must be a constant set after the last label",
            r->name);
    }

    bad = v & ~r->write_mask;
    if (bad != 0) {
        return FASM_FAIL(as, FASM_E_REG_MASK, "%s: bit %d not allowed", r->name, __builtin_ctz(bad));
    }

    if (gpio) {
        bad = v & as->env->gpio_busy;
        if (bad != 0) {
            return FASM_FAIL(as, FASM_E_GPIO_BUSY, "GPIO%d is used by another function",
                __builtin_ctz(bad));
        }
        as->gpio_used |= v;
    }
    return true;
}

bool fasm_memory(struct fasm *as, bool store, uint8_t r, struct fasm_memory *out)
{
    size_t index;

    if (!lookup(as, &out->is_reg, &index)) {
        return false;
    }
    if ((entry_perm(as, out->is_reg, index) & (store ? FASM_W : FASM_R)) == 0) {
        return FASM_FAIL(as, FASM_E_PERM, "%s cannot be %s", entry_name(as, out->is_reg, index),
            store ? "written" : "read");
    }
    out->addr = out->is_reg ? as->env->regs[index].addr : as->env->fields[index].offset;
    return !store || !out->is_reg || check_write(as, &as->env->regs[index], r);
}

/* --- Statements --- */

static bool instruction(struct fasm *as, struct fasm_token t)
{
    if (as->name[0] == '\0') {
        return FASM_FAIL(as, FASM_E_DIRECTIVE, ".func must come first");
    }
    as->terminated = false;
    return isa_instruction(as, t);
}

static bool directive(struct fasm *as, struct fasm_token t)
{
    if (fasm_token_is(t, ".func")) {
        struct fasm_token name = fasm_ident(as);

        if (as->name[0] != '\0') {
            return FASM_FAIL(as, FASM_E_DIRECTIVE, ".func is given twice");
        }
        if (name.len == 0 || name.len > FASM_MAX_NAME || memchr(name.s, '.', name.len) != NULL) {
            return FASM_FAIL(as, FASM_E_DIRECTIVE,
                "function name must be 1-%d letters, digits or underscores", FASM_MAX_NAME);
        }
        memcpy(as->name, name.s, name.len);
        as->name[name.len] = '\0';
        return true;
    }

    if (as->name[0] == '\0') {
        return FASM_FAIL(as, FASM_E_DIRECTIVE, ".func must come first");
    }

    if (fasm_token_is(t, ".period")) {
        int32_t ms;

        if (as->has_period) {
            return FASM_FAIL(as, FASM_E_DIRECTIVE, ".period is given twice");
        }
        if (as->num_words > 0 || as->num_labels > 0) {
            return FASM_FAIL(as, FASM_E_DIRECTIVE, ".period must come directly after .func");
        }
        if (!fasm_imm(as, FASM_PERIOD_STEP, FASM_PERIOD_MAX, &ms)) {
            return false;
        }
        if (ms % FASM_PERIOD_STEP != 0) {
            return FASM_FAIL(as, FASM_E_RANGE, "period must be a multiple of %d ms",
                FASM_PERIOD_STEP);
        }
        as->period_ms = (uint32_t)ms;
        as->has_period = true;
        return true;
    }

    return FASM_FAIL(as, FASM_E_DIRECTIVE, "unknown directive '" FASM_TOKEN_FMT "'", FASM_TOKEN_ARG(t));
}

static bool statement(struct fasm *as)
{
    struct fasm_token t;

    if (at_end(as)) {
        return true;
    }

    t = fasm_ident(as);
    if (t.len == 0) {
        return FASM_FAIL(as, FASM_E_SYNTAX, "expected an instruction, label or directive");
    }

    if (fasm_accept(as, ':')) {
        if (!define_label(as, t)) {
            return false;
        }
        if (at_end(as)) {
            return true;
        }
        t = fasm_ident(as);
        if (t.len == 0) {
            return FASM_FAIL(as, FASM_E_SYNTAX, "expected an instruction after the label");
        }
    }

    if (!(t.s[0] == '.' ? directive(as, t) : instruction(as, t))) {
        return false;
    }
    return at_end(as) || FASM_FAIL(as, FASM_E_SYNTAX, "unexpected text at the end of the line");
}

static bool finish(struct fasm *as)
{
    if (as->name[0] == '\0') {
        return fasm_fail_at(as, 0, FASM_E_DIRECTIVE, ".func is missing");
    }
    for (size_t i = 0; i < as->num_labels; i++) {
        if (!as->labels[i].defined) {
            struct fasm_token t = { as->labels[i].name, as->labels[i].len };

            return fasm_fail_at(as, as->labels[i].line, FASM_E_LABEL,
                "label '" FASM_TOKEN_FMT "' is not defined", FASM_TOKEN_ARG(t));
        }
    }
    if (!as->terminated) {
        return FASM_FAIL(as, FASM_E_NO_RET, "the last instruction must be ret, fail or j");
    }
    return true;
}

enum fasm_err fasm_assemble(struct fasm *as, const struct fasm_env *env, const char *src,
    size_t len)
{
    const char *src_end = src + len;

    memset(as, 0, sizeof(*as));
    as->env = env;
    as->init = isa_zero_regs;
    as->known = isa_zero_regs;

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

    if (as->err == FASM_OK) {
        finish(as);
    }
    if (as->err != FASM_OK) {
        /* Never leave a partial program that could be run by mistake */
        memset(as->code, 0, sizeof(as->code));
        as->num_words = 0;
    }
    return as->err;
}
