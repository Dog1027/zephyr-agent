/* Checked assembler: everything that does not depend on the instruction set, which
 * is in src/isa/. The language is described in docs/assembly.md.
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
        [FASM_E_NO_RET] = "NO_RET",
        [FASM_E_UNINIT] = "UNINIT",
        [FASM_E_PIN] = "PIN",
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

bool fasm_value(struct fasm *as, int64_t *out)
{
    const char *start = as->p;
    struct fasm_token t = fasm_ident(as);

    for (size_t i = 0; t.len > 0 && i < as->env->num_pins; i++) {
        if (fasm_token_is(t, as->env->pins[i].name)) {
            *out = as->env->pins[i].gpio;
            return true;
        }
    }
    if (t.len > 0) {
        return FASM_FAIL(as, FASM_E_NAME, "'" FASM_TOKEN_FMT "' is not a number or a pin", FASM_TOKEN_ARG(t));
    }
    as->p = start;
    return fasm_number(as, out);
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
    as->labels[idx].word = (uint8_t)as->num_words;

    for (size_t i = 0; i < as->num_fixups; i++) {
        if (!as->fixups[i].pending || as->fixups[i].label != idx) {
            continue;
        }
        isa_patch_jump(&as->code[as->fixups[i].word],
            (int32_t)(as->num_words - as->fixups[i].word) * 4);
        as->fixups[i].pending = false;
    }

    /* After ret/fail/j, init is all ones, so it does not affect the result. If nothing has jumped
     * here either, this is only reached from below. Assume the registers from above then:
     * jump_back() checks it.
     */
    as->init &= as->labels[idx].init;
    if (as->terminated && as->init == UINT32_MAX) {
        as->init = as->init_at_end;
    }
    as->labels[idx].init = as->init;
    as->known = isa_zero_regs;
    as->terminated = false;
    return true;
}

/* The loop is limited by a check in front of the jump, which counts the instructions */
static bool jump_back(struct fasm *as, uint32_t word, size_t label)
{
    size_t start = as->labels[label].word;
    uint32_t cost = 0;

    /* What follows the label was checked with these registers */
    if ((as->init & as->labels[label].init) != as->labels[label].init) {
        return FASM_FAIL(as, FASM_E_UNINIT, "at the jump back to '%.*s', not all registers are written that were "
            "written when it was reached first", (int)as->labels[label].len, as->labels[label].name);
    }
    for (size_t i = start; i < as->num_words; i++) {
        cost += isa_cost(as->code[i]);
    }
    if (!isa_emit_loop_check(as, cost) || !fasm_emit(as, word)) {
        return false;
    }
    isa_patch_jump(&as->code[as->num_words - 1], ((int32_t)start - (int32_t)(as->num_words - 1)) * 4);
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
        return jump_back(as, word, idx);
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
    as->init_at_end = as->init;
    as->terminated = true;
    as->init = UINT32_MAX;
    as->known = isa_zero_regs;
}

/* --- Named memory --- */

/* FASM_MAX_VARS if there is none. An empty name finds an unused place. */
static size_t find_var(struct fasm *as, struct fasm_token t)
{
    size_t i = 0;

    while (i < FASM_MAX_VARS && !fasm_token_is(t, as->vars[i])) {
        i++;
    }
    return i;
}

static bool declare_output(struct fasm *as, struct fasm_token t)
{
    size_t i = find_var(as, t);

    if (t.len == 0 || t.len > FASM_MAX_VAR || memchr(t.s, '.', t.len) != NULL) {
        return FASM_FAIL(as, FASM_E_DIRECTIVE, "name must be 1-%d letters, digits or underscores", FASM_MAX_VAR);
    }
    for (size_t k = 0; k < as->env->num_fields; k++) {
        if (fasm_token_is(t, as->env->fields[k].name)) {
            return FASM_FAIL(as, FASM_E_DIRECTIVE, "%s has a fixed meaning, use another name",
                as->env->fields[k].name);
        }
    }
    if (as->env->vars == NULL) {
        return FASM_FAIL(as, FASM_E_DIRECTIVE, ".out is not possible here");
    }
    if (i == FASM_MAX_VARS) {
        i = find_var(as, (struct fasm_token){ "", 0 });
    }
    if (i == FASM_MAX_VARS) {
        return FASM_FAIL(as, FASM_E_TOO_LARGE, "more than %d shared values", FASM_MAX_VARS);
    }
    memcpy(as->vars[i], t.s, t.len);
    as->vars[i][t.len] = '\0';
    as->vars_out |= BIT32(i);
    return true;
}

bool fasm_memory(struct fasm *as, bool store, int32_t *offset)
{
    struct fasm_token t = fasm_ident(as);
    size_t i;

    if (t.len <= 4 || memcmp(t.s, "ctx.", 4) != 0) {
        return FASM_FAIL(as, FASM_E_SYNTAX, "only ctx.<field> can be loaded and stored; for hardware use call");
    }
    t.s += 4;
    t.len -= 4;
    for (i = 0; i < as->env->num_fields; i++) {
        const struct fasm_field *f = &as->env->fields[i];

        if (!fasm_token_is(t, f->name)) {
            continue;
        }
        if ((f->perm & (store ? FASM_W : FASM_R)) == 0) {
            return FASM_FAIL(as, FASM_E_PERM, "%s cannot be %s", f->name, store ? "written" : "read");
        }
        *offset = f->offset;
        return true;
    }
    i = find_var(as, t);
    if (store && (i == FASM_MAX_VARS || (as->vars_out & BIT32(i)) == 0)) {
        return FASM_FAIL(as, FASM_E_NAME, "ctx." FASM_TOKEN_FMT ": to write a shared value, declare it with .out "
            FASM_TOKEN_FMT, FASM_TOKEN_ARG(t), FASM_TOKEN_ARG(t));
    }
    if (i == FASM_MAX_VARS) {
        return FASM_FAIL(as, FASM_E_NAME, "unknown name 'ctx." FASM_TOKEN_FMT "'", FASM_TOKEN_ARG(t));
    }
    if ((as->vars_out & BIT32(i)) == 0) {
        as->vars_in |= BIT32(i);
    }
    *offset = as->env->vars_offset + (int32_t)i * 4;
    return true;
}

/* --- Calls of the firmware: the only way to the hardware --- */

/* The pin must be known now, to ask the user if necessary, and to switch it off at the end */
static bool claim_pin(struct fasm *as, const struct fasm_builtin *call, uint8_t r)
{
    const struct fasm_env *env = as->env;

    if ((as->known & BIT32(r)) == 0) {
        return FASM_FAIL(as, FASM_E_PIN, "%s: set the pin right before the call, for example li a0, %s",
            call->name, env->num_pins > 0 ? env->pins[0].name : "8");
    }
    for (size_t i = 0; i < env->num_pins; i++) {
        uint32_t bit = BIT32(env->pins[i].gpio);

        if (as->value[r] != env->pins[i].gpio) {
            continue;
        }
        if (env->pins[i].input) {
            return FASM_FAIL(as, FASM_E_PIN, "%s is an input", env->pins[i].name);
        }
        as->gpio_used |= bit;
        return true;
    }
    return FASM_FAIL(as, FASM_E_PIN, "%s: %ld is not a pin", call->name, (long)(int32_t)as->value[r]);
}

/* LLMs call it to send a pulse. That can only be seen if the pin is known. */
static bool is_no_output(struct fasm *as, uint8_t r)
{
    const struct fasm_env *env = as->env;

    for (size_t i = 0; (as->known & BIT32(r)) != 0 && i < env->num_pins; i++) {
        if (as->value[r] == env->pins[i].gpio && !env->pins[i].input) {
            return FASM_FAIL(as, FASM_E_PIN, "%s is an output, this only measures. To send a pulse: pin_set, "
                "delay_us, pin_set", env->pins[i].name);
        }
    }
    return true;
}

bool fasm_call(struct fasm *as, uint8_t first_arg, uint32_t *index)
{
    struct fasm_token t = fasm_ident(as);

    for (size_t i = 0; i < as->env->num_builtins; i++) {
        const struct fasm_builtin *call = &as->env->builtins[i];

        if (!fasm_token_is(t, call->name)) {
            continue;
        }
        for (uint8_t arg = 0; arg < call->num_args; arg++) {
            if ((as->init & BIT32(first_arg + arg)) == 0) {
                return FASM_FAIL(as, FASM_E_UNINIT, "%s needs %u arguments, number %u is not set",
                    call->name, call->num_args, arg + 1U);
            }
        }
        if ((call->flags & FASM_BUILTIN_USES_PIN) != 0 && !claim_pin(as, call, first_arg)) {
            return false;
        }
        if ((call->flags & FASM_BUILTIN_MEASURES) != 0 && !is_no_output(as, first_arg)) {
            return false;
        }
        if ((call->flags & FASM_BUILTIN_NO_RESULT) == 0) {
            fasm_set_unknown(as, first_arg);
        }
        *index = (uint32_t)i;
        return true;
    }
    return FASM_FAIL(as, FASM_E_NAME, "there is no function '" FASM_TOKEN_FMT "' to call", FASM_TOKEN_ARG(t));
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

    if (fasm_token_is(t, ".period")) { /* a thing that LLMs like to write */
        return FASM_FAIL(as, FASM_E_DIRECTIVE, "a function has no period, that is given in a rule: rule create %s "
            "every 1 do call %s",
            as->name, as->name);
    }

    if (fasm_token_is(t, ".out")) {
        if (as->num_words > 0 || as->num_labels > 0) {
            return FASM_FAIL(as, FASM_E_DIRECTIVE, ".out must come before the first instruction");
        }
        return declare_output(as, fasm_ident(as));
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
    if (at_end(as)) {
        return true;
    }
    return *as->p == ';' || *as->p == '/' ? FASM_FAIL(as, FASM_E_SYNTAX, "comments start with #")
                                          : FASM_FAIL(as, FASM_E_SYNTAX, "unexpected text at the end of the line");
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
    if (env->vars != NULL) {
        memcpy(as->vars, *env->vars, sizeof(as->vars));
    }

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
        /* Never leave a partial function that could be run by mistake */
        memset(as->code, 0, sizeof(as->code));
        as->num_words = 0;
    }
    return as->err;
}
