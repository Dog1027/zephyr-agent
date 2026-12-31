#include "rule.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <zephyr/sys/util.h>

#include "board.h"
#include "clock.h"
#include "devices.h"
#include "events.h"
#include "functions.h"
#include "names.h"
#include "runtime.h"

enum { RULE_START = -2, RULE_NONE = -1 };
enum { OP_GT, OP_GE, OP_LT, OP_LE, OP_EQ, OP_NE };

/* --- Parser --- */

struct parser {
    struct rule *rule;
    struct rule_calls *calls;
    const char *p;
    char word[DEVICES_MAX_VALUE_NAME + 1]; /* the current one, empty at the end */
    const char *start, *end; /* where it is */
    uint8_t num_terms, num_steps;
    size_t text_used;
    char *error;
    size_t cap;
};

static bool fail(struct parser *ps, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(ps->error, ps->cap, fmt, ap);
    va_end(ap);
    return false;
}

/* Quotes and brackets around conditions and actions are not needed, but LLMs like them */
static void next(struct parser *ps)
{
    static const char skip[] = " \t\r\n\"'()[]{}";
    size_t n = 0;

    ps->p += strspn(ps->p, skip);
    ps->start = ps->p;
    if (*ps->p == ',') { /* only separates times and days */
        ps->p++;
        next(ps);
        return;
    }
    if (*ps->p == ';' || *ps->p == '&' || *ps->p == '|') {
        char c = *ps->p;

        while (*ps->p == c && n < 2) {
            ps->word[n++] = *ps->p++;
        }
    }
    else {
        while (*ps->p != '\0' && strchr(skip, *ps->p) == NULL && strchr(";&|,", *ps->p) == NULL) {
            if (n < sizeof(ps->word) - 1) {
                ps->word[n++] = *ps->p;
            }
            ps->p++;
        }
    }
    ps->word[n] = '\0';
    ps->end = ps->p;
}

static bool is(const struct parser *ps, const char *a)
{
    return strcmp(ps->word, a) == 0;
}

static bool accept(struct parser *ps, const char *a)
{
    if (!is(ps, a)) {
        return false;
    }
    next(ps);
    return true;
}

/* Seconds, or with s, m, h or ms. At most a week. */
static bool duration(struct parser *ps, const char *what, uint32_t *ms)
{
    char *end;
    uint32_t factor = 1000, thousandths = 0;
    unsigned long n = strtoul(ps->word, &end, 10);

    if (*end == '.') {
        end++;
        for (uint32_t digit = 100; *end >= '0' && *end <= '9'; digit /= 10) {
            thousandths += (uint32_t)(*end++ - '0') * digit;
        }
    }
    if (strcmp(end, "ms") == 0) {
        factor = 1;
    }
    else if (strcmp(end, "m") == 0 || strcmp(end, "min") == 0) {
        factor = 60 * 1000;
    }
    else if (strcmp(end, "h") == 0) {
        factor = 60 * 60 * 1000;
    }
    else if (strcmp(end, "s") != 0 && *end != '\0') {
        factor = 0;
    }
    if (ps->word[0] < '0' || ps->word[0] > '9' || factor == 0 || n > 7 * 24 * 60 * 60 * 1000 / factor) {
        return fail(ps, "'%s' must be a time for %s: seconds, or for example 500ms, 10m or 2h", ps->word, what);
    }
    *ms = (uint32_t)n * factor + thousandths * factor / 1000;
    next(ps);
    return true;
}

static bool operator_of(const char *word, uint8_t *op)
{
    static const struct {
        const char *word;
        uint8_t op;
    } ops[] = {
        { "-gt", OP_GT }, { "-ge", OP_GE }, { "-lt", OP_LT }, { "-le", OP_LE }, { "-eq", OP_EQ }, { "-ne", OP_NE },
        { ">", OP_GT }, { ">=", OP_GE }, { "<", OP_LT }, { "<=", OP_LE }, { "==", OP_EQ }, { "=", OP_EQ },
        { "!=", OP_NE },
    };

    for (size_t i = 0; i < ARRAY_SIZE(ops); i++) {
        if (strcmp(word, ops[i].word) == 0) {
            *op = ops[i].op;
            return true;
        }
    }
    return false;
}

/* -5, 24.5: in thousandths, what is smaller is ignored */
static bool number(const char *s, int64_t *milli)
{
    bool negative = *s == '-';
    int64_t n = 0;
    size_t digits = 0;

    for (s += negative; *s >= '0' && *s <= '9' && digits < 12; s++, digits++) {
        n = n * 10 + (*s - '0');
    }
    n *= MILLI;
    if (*s == '.' && digits > 0) {
        s++;
        for (int factor = MILLI / 10; *s >= '0' && *s <= '9'; s++, factor /= 10) {
            n += (*s - '0') * factor;
        }
    }
    *milli = negative ? -n : n;
    return digits > 0 && *s == '\0';
}

static bool ends_term(const struct parser *ps)
{
    static const char *const words[] = { "and", "or", "&&", "||", "-a", "-o", "for", "do", "then" };

    for (size_t i = 0; i < ARRAY_SIZE(words); i++) {
        if (is(ps, words[i])) {
            return true;
        }
    }
    return false;
}

bool rule_parse_arg(const char *word, struct rule_arg *arg)
{
    const struct pin *pin = names_find_pin(word);
    int input = pin == NULL ? runtime_find_input(word) : -1;
    char *end;
    long long value = strtoll(word, &end, strncasecmp(word, "0x", 2) == 0 ? 16 : 10);

    arg->is_input = input >= 0;
    arg->value = input >= 0 ? input : pin != NULL ? pin->gpio : (int32_t)value;
    return pin != NULL || input >= 0 || (end != word && *end == '\0' && value >= INT32_MIN && value <= UINT32_MAX);
}

static bool too_many_calls(struct parser *ps)
{
    return fail(ps, "more than %d functions in a rule", RULE_MAX_CALLS);
}

/* The function with this name for conditions, -1 if there is none. All conditions of the rule share it. */
static int find_value(struct parser *ps)
{
    struct rule_calls *calls = ps->calls;

    if (!functions_exists(ps->word)) {
        return -1;
    }
    for (size_t i = 0; i < calls->num; i++) {
        if (calls->call[i].is_value && strcmp(calls->call[i].name, ps->word) == 0) {
            return (int)i;
        }
    }
    if (calls->num < RULE_MAX_CALLS) {
        strcpy(calls->call[calls->num].name, ps->word);
        calls->call[calls->num].is_value = true;
    }
    return (int)calls->num++;
}

static bool no_input(struct parser *ps)
{
    char names[256];
    int device = devices_find(ps->word);
    size_t n;

    if (device >= 0) { /* a sensor, which needs one of its values after the name, or a bus */
        devices_describe((size_t)device, names, sizeof(names));
        if (device >= NUM_PINS + NUM_SENSORS) {
            return fail(ps, "'%s' is an I2C bus and no input. %s", ps->word, names);
        }
        return fail(ps, "'%s' alone is no input, it needs one of its values. %s", ps->word, names);
    }
    runtime_input_names(names, sizeof(names));
    n = strlen(names);
    for (size_t i = 0; functions_name(i) != NULL && n < sizeof(names); i++) {
        n += (size_t)snprintf(names + n, sizeof(names) - n, " %s", functions_name(i));
    }
    return fail(ps, "there is no input '%s', only%s", ps->word, names);
}

static bool term(struct parser *ps, bool or_before)
{
    struct rule *rule = ps->rule;
    struct rule_term *t = &rule->term[ps->num_terms];
    char name[sizeof(ps->word)];
    int input = runtime_find_input(ps->word);

    if (ps->num_terms == RULE_MAX_TERMS) {
        return fail(ps, "more than %d comparisons", RULE_MAX_TERMS);
    }
    *t = (struct rule_term){ .is_call = input < 0, .or_before = or_before };
    if (input < 0) {
        input = find_value(ps);
        if (input < 0) {
            return no_input(ps);
        }
        if (input >= RULE_MAX_CALLS) {
            return too_many_calls(ps);
        }
    }
    t->input = (uint16_t)input;
    rule->needs_clock |= strcmp(ps->word, "clock") == 0;
    strcpy(name, ps->word);
    next(ps);
    ps->num_terms++;
    /* A pin alone: "button", "button on" or "button off" */
    if (is(ps, "on") || is(ps, "off")) {
        t->op = is(ps, "on") ? OP_NE : OP_EQ;
        next(ps);
        return true;
    }
    if (ends_term(ps) && names_find_pin(name) != NULL) {
        t->op = OP_NE;
        return true;
    }
    if (!operator_of(ps->word, &t->op)) {
        return fail(ps, "after %s, '%s' must be -gt, -ge, -lt, -le, -eq or -ne", name, ps->word);
    }
    next(ps);
    if (is(ps, "on") || is(ps, "off")) {
        t->value = is(ps, "on") ? MILLI : 0;
    }
    else if (clock_parse(ps->word) >= 0) {
        t->value = clock_parse(ps->word) * MILLI;
    }
    else if (!number(ps->word, &t->value)) {
        return fail(ps, "'%s' must be a number to compare %s with", ps->word, name);
    }
    if (names_find_pin(name) != NULL && t->value != 0 && t->value != MILLI) {
        return fail(ps, "%s is a pin, it is only on or off. "
            FUNCTIONS_TEXT("To get a number from it, such as the length of its pulses, write a function, see function manual"), name);
    }
    next(ps);
    return true;
}

static bool condition(struct parser *ps, size_t branch)
{
    struct rule *rule = ps->rule;
    bool or_before = false;

    rule->branch[branch].first_term = ps->num_terms;
    while (true) {
        if (!term(ps, or_before)) {
            return false;
        }
        if (is(ps, "or") || is(ps, "||") || is(ps, "-o")) {
            or_before = true;
        }
        else if (is(ps, "and") || is(ps, "&&") || is(ps, "-a")) {
            or_before = false;
        }
        else {
            break;
        }
        next(ps);
    }
    rule->branch[branch].num_terms = ps->num_terms - rule->branch[branch].first_term;
    return !accept(ps, "for") || duration(ps, "for", &rule->branch[branch].for_ms);
}

/* What separates actions, or comes after them */
static bool is_end(const struct parser *ps)
{
    return ps->word[0] == '\0' || is(ps, ";") || is(ps, "else");
}

/* The text as it was written, without quotes around it */
static bool notification(struct parser *ps, struct rule_step *step)
{
    const char *start = ps->start, *end = start;
    size_t len;

    while (!is_end(ps)) {
        end = ps->end;
        next(ps);
    }
    len = (size_t)(end - start);
    if (len == 0) {
        return fail(ps, "notify needs a text here, for example notify it is hot");
    }
    if (ps->text_used + len + 1 > sizeof(ps->rule->text)) {
        return fail(ps, "the texts of notify are longer than %d bytes", RULE_MAX_TEXT - 1);
    }
    step->arg = ps->text_used;
    memcpy(ps->rule->text + ps->text_used, start, len); /* the rest is 0 */
    ps->text_used += len + 1;
    return true;
}

static bool pin_action(struct parser *ps, struct rule_step *step)
{
    const struct pin *pin = names_find_pin(ps->word);

    if (pin == NULL && devices_find(ps->word) >= 0) {
        return fail(ps, devices_find(ps->word) < NUM_PINS + NUM_SENSORS
            ? "%s is a sensor: only for conditions, and cannot be switched"
            : "%s is an I2C bus and cannot be switched", ps->word);
    }
    if (pin == NULL || pin->input) {
        return fail(ps, pin == NULL ? "there is no pin '%s'" : "%s is an input and cannot be switched", ps->word);
    }
    step->gpio = pin->gpio;
    ps->rule->gpio_used |= BIT(pin->gpio);
    next(ps);
    step->on = is(ps, "on");
    if (is(ps, "on") || is(ps, "off")) {
        next(ps);
        return true;
    }
    if (accept(ps, "toggle")) {
        step->action = RULE_TOGGLE;
        return true;
    }
    if (!accept(ps, "blink")) {
        return fail(ps, "'%s' must be on, off, toggle or blink MS", ps->word);
    }
    step->action = RULE_BLINK;
    step->arg = strtoul(ps->word, NULL, 10);
    if (step->arg < 20 || step->arg > 60 * 60 * 1000) {
        return fail(ps, "'%s' must be the milliseconds for blink, at least 20", ps->word);
    }
    next(ps);
    return true;
}

/* At the word when, after do. With what is there, the LLM only has to copy it. */
static bool needs_two_rules(struct parser *ps)
{
    return fail(ps, "a rule cannot have when after do. Make two rules, both keep running: this one without that part, "
        "and rule create NAME2 %s", ps->start);
}

/* A loaded function, or one of the firmware. Whether it exists is checked later. */
static bool call_action(struct parser *ps, struct rule_step *step)
{
    struct rule_call *call = &ps->calls->call[ps->calls->num];

    if (ps->calls->num == RULE_MAX_CALLS) {
        return too_many_calls(ps);
    }
    if (is_end(ps) || strlen(ps->word) >= sizeof(call->name)) {
        return fail(ps, "call needs the name of a function here, not '%s'", ps->word);
    }
    strcpy(call->name, ps->word);
    next(ps);
    while (!is_end(ps) && !is(ps, "&&")) {
        if (call->num_args == ARRAY_SIZE(call->arg)) {
            return fail(ps, "too many numbers for call %s", call->name);
        }
        if (is(ps, "when")) {
            return needs_two_rules(ps);
        }
        if (!rule_parse_arg(ps->word, &call->arg[call->num_args])) {
            return fail(ps, "'%s' is not a number: decimal, hexadecimal with 0x, or a value such as temp.die_temp", ps->word);
        }
        call->num_args++;
        next(ps);
    }
    step->action = RULE_CALL;
    step->arg = ps->calls->num++;
    return true;
}

static bool actions(struct parser *ps, size_t branch)
{
    struct rule *rule = ps->rule;

    rule->branch[branch].first_step = ps->num_steps;
    do {
        struct rule_step *step = &rule->step[ps->num_steps];

        if (is_end(ps) && ps->num_steps > rule->branch[branch].first_step) {
            break; /* ; at the end */
        }
        if (ps->num_steps == RULE_MAX_STEPS) {
            return fail(ps, "more than %d actions", RULE_MAX_STEPS);
        }
        *step = (struct rule_step){ .action = RULE_PIN };
        if (accept(ps, "pin")) {
            if (!pin_action(ps, step)) {
                return false;
            }
        }
        else if (accept(ps, "sleep")) {
            step->action = RULE_SLEEP;
            if (!duration(ps, "sleep", &step->arg)) {
                return false;
            }
            if (step->arg < RUNTIME_ROUND_MS) {
                return fail(ps, "rules are not that fast, sleep needs at least %dms"
                    FUNCTIONS_TEXT(". For shorter signals, write a function with wait_us, see function manual"), RUNTIME_ROUND_MS);
            }
        }
        else if (accept(ps, "notify")) {
            step->action = RULE_NOTIFY;
            if (!notification(ps, step)) {
                return false;
            }
        }
        else if (IS_ENABLED(CONFIG_APP_ASSEMBLY) && ((void)accept(ps, "function"), accept(ps, "call"))) { /* function call, as in the shell */
            if (!call_action(ps, step)) {
                return false;
            }
        }
        else if (is(ps, "when") && rule->kind != RULE_WHEN && ps->num_steps > 0) {
            return needs_two_rules(ps);
        }
        else if (is(ps, "when")) {
            return fail(ps, "a rule with when is checked all the time, so do not use '%s' after do: rule create NAME "
                "when CONDITION [for SECONDS] do ACTIONS [else ACTIONS]", ps->word);
        }
        else {
            return fail(ps, "'%s' is not possible here. The actions are pin PIN on|off|toggle, pin PIN blink MS, sleep "
                            "SECONDS" FUNCTIONS_TEXT(",") FUNCTIONS_NONE_TEXT(" and") " notify TEXT" FUNCTIONS_TEXT(" and call FUNCTION")
                            ", separated by ;", ps->word);
        }
        ps->num_steps++;
    } while (accept(ps, ";") || accept(ps, "&&"));
    rule->branch[branch].num_steps = ps->num_steps - rule->branch[branch].first_step;
    return true;
}

static bool expect_do(struct parser *ps)
{
    return accept(ps, "do") || accept(ps, "then") || fail(ps, "'%s' comes where do and the actions must be", ps->word);
}

static bool parse_when(struct parser *ps)
{
    struct rule *rule = ps->rule;
    size_t n = 0;

    while (true) {
        if (n == RULE_MAX_BRANCHES) {
            return fail(ps, "more than %d cases", RULE_MAX_BRANCHES);
        }
        if (!condition(ps, n) || !expect_do(ps) || !actions(ps, n)) {
            return false;
        }
        n++;
        if (!accept(ps, "else")) {
            break;
        }
        if (!accept(ps, "when") && !accept(ps, "if")) {
            accept(ps, "do");
            if (n == RULE_MAX_BRANCHES) {
                return fail(ps, "more than %d cases", RULE_MAX_BRANCHES);
            }
            if (!actions(ps, n)) {
                return false;
            }
            n++;
            break;
        }
    }
    rule->num_branches = (uint8_t)n;
    return true;
}

static bool parse_timed(struct parser *ps)
{
    struct rule *rule = ps->rule;
    uint32_t total = 0;

    if (!duration(ps, "it", &rule->period_ms) || !expect_do(ps) || !actions(ps, 0)) {
        return false;
    }
    rule->num_branches = 1;
    for (size_t i = 0; i < ps->num_steps; i++) {
        total += rule->step[i].action == RULE_SLEEP ? rule->step[i].arg : 0;
    }
    if (rule->kind == RULE_EVERY && (rule->period_ms < 10 || total > rule->period_ms)) {
        return fail(ps, "the time for every must be at least as long as all sleep together, and at least 10ms. For "
            "something that happens only once, use after instead of every");
    }
    return true;
}

static int weekday(const char *word)
{
    for (int i = 0; i < 7; i++) {
        if (strncasecmp(word, clock_weekdays[i], 3) == 0) { /* also "monday" */
            return i;
        }
    }
    return -1;
}

/* Times, and then days: 07:00,19:30 mon,wed or mon-fri or daily */
static bool parse_at(struct parser *ps)
{
    struct rule *rule = ps->rule;

    while (clock_parse(ps->word) >= 0) {
        if (rule->num_times == RULE_MAX_TIMES) {
            return fail(ps, "more than %d times", RULE_MAX_TIMES);
        }
        rule->minute[rule->num_times++] = (uint16_t)clock_parse(ps->word);
        next(ps);
    }
    if (rule->num_times == 0) {
        return fail(ps, "'%s' must be a time of the day such as 07:00", ps->word);
    }
    if (accept(ps, "once")) {
        if (rule->num_times > 1) {
            return fail(ps, "once needs a single time");
        }
        rule->once = true;
    }
    if (accept(ps, "daily") || is(ps, "do")) {
        rule->days = 0x7F;
    }
    while (weekday(ps->word) >= 0) {
        const char *dash = strchr(ps->word, '-');
        int day = weekday(ps->word), last = dash != NULL ? weekday(dash + 1) : day;

        if (last < 0) {
            break;
        }
        rule->days |= BIT(day);
        while (day != last) {
            day = (day + 1) % 7;
            rule->days |= BIT(day);
        }
        next(ps);
    }
    if (!expect_do(ps) || !actions(ps, 0)) {
        return false;
    }
    if (rule->days == 0) {
        return fail(ps, "the days must be for example mon,wed or mon-fri");
    }
    rule->num_branches = 1;
    rule->needs_clock = true;
    return true;
}

bool rule_parse(struct rule *rule, struct rule_calls *calls, const char *text, char *error, size_t cap)
{
    struct parser ps = { .rule = rule, .calls = calls, .p = text, .error = error, .cap = cap };
    bool ok;

    memset(rule, 0, sizeof(*rule));
    memset(calls, 0, sizeof(*calls));
    next(&ps);
    if (accept(&ps, "when") || accept(&ps, "if")) {
        rule->kind = RULE_WHEN;
        ok = parse_when(&ps);
    }
    else if (accept(&ps, "every")) {
        rule->kind = RULE_EVERY;
        ok = parse_timed(&ps);
    }
    else if (accept(&ps, "at")) {
        rule->kind = RULE_AT;
        ok = parse_at(&ps);
    }
    else if (accept(&ps, "after")) {
        rule->kind = RULE_AFTER;
        ok = parse_timed(&ps);
    }
    else {
        return fail(&ps, "NAME must be a single word. After it comes when CONDITION, every SECONDS, at HH:MM or after "
            "SECONDS, not '%s'", ps.word);
    }
    if (ok && rule->kind != RULE_WHEN && (is(&ps, "else") || is(&ps, "when"))) {
        return fail(&ps, "'%s' is only possible in a rule with when: rule create NAME when CONDITION do ACTIONS else "
            "ACTIONS", ps.word);
    }
    return ok && (ps.word[0] == '\0' || fail(&ps, "'%s' is not expected there. Actions are separated by ;", ps.word));
}

/* --- Running --- */

static bool reached(uint32_t now, uint32_t time)
{
    return (int32_t)(now - time) >= 0;
}

static bool compare(uint8_t op, int64_t a, int64_t b)
{
    switch (op) {
    case OP_GT: return a > b;
    case OP_GE: return a >= b;
    case OP_LT: return a < b;
    case OP_LE: return a <= b;
    case OP_EQ: return a == b;
    default: return a != b;
    }
}

static bool is_true(const struct rule *rule, const struct rule_state *state, size_t branch)
{
    bool result = false, all = true;

    for (size_t i = 0; i < rule->branch[branch].num_terms; i++) {
        size_t term = rule->branch[branch].first_term + i;
        const struct rule_term *t = &rule->term[term];

        if (t->or_before) {
            result |= all;
            all = true;
        }
        all = all && compare(t->op, state->value[term], t->value);
    }
    return result || all;
}

/* True for as long as it must be */
static bool is_due(const struct rule *rule, struct rule_state *state, size_t branch, uint32_t now)
{
    if (!is_true(rule, state, branch)) {
        state->held &= ~BIT(branch);
        return false;
    }
    if ((state->held & BIT(branch)) == 0) {
        state->held |= BIT(branch);
        state->since[branch] = now;
    }
    return now - state->since[branch] >= rule->branch[branch].for_ms;
}

static void begin(const struct rule *rule, struct rule_state *state, size_t branch)
{
    state->step = rule->branch[branch].first_step;
    state->end = state->step + rule->branch[branch].num_steps;
    state->sleeping = false;
    state->blinking = false;
}

/* The branch that counts now, RULE_NONE without else */
static int find_branch(const struct rule *rule, struct rule_state *state, uint32_t now)
{
    int found = RULE_NONE;

    for (size_t i = 0; i < rule->num_branches; i++) {
        /* All of them, for the times */
        if ((rule->branch[i].num_terms == 0 || is_due(rule, state, i, now)) && found == RULE_NONE) {
            found = (int)i;
        }
    }
    return found;
}

/* Once in each of the minutes. Not in the one in which the rule was made: then it is over. */
static bool is_time(const struct rule *rule, struct rule_state *state)
{
    struct clock_time now;

    if (!clock_get(&now) || now.minutes == state->last_minute) {
        return false;
    }
    if (state->last_minute == 0) {
        state->last_minute = now.minutes;
        return false;
    }
    state->last_minute = now.minutes;
    for (size_t i = 0; i < rule->num_times; i++) {
        if (rule->minute[i] == now.minute && (rule->days & BIT(now.weekday)) != 0) {
            return true;
        }
    }
    return false;
}

static void check(const struct rule *rule, struct rule_state *state, uint32_t now)
{
    int branch;

    switch (rule->kind) {
    case RULE_WHEN:
        branch = find_branch(rule, state, now);
        if (branch != state->active) {
            /* Without else, the actions go on when the condition is no longer true */
            if (branch != RULE_NONE) {
                begin(rule, state, (size_t)branch);
            }
            state->active = (int8_t)branch;
        }
        break;
    case RULE_EVERY:
        if (reached(now, state->next)) {
            begin(rule, state, 0);
            state->next += rule->period_ms;
            if (reached(now, state->next)) { /* late by a whole period: skip, do not catch up */
                state->next = now + rule->period_ms;
            }
        }
        break;
    case RULE_AT:
        if (!state->over && is_time(rule, state)) {
            begin(rule, state, 0);
            state->over = rule->once;
        }
        break;
    case RULE_AFTER:
        if (state->active != 0 && reached(now, state->next)) {
            begin(rule, state, 0);
            state->active = 0;
        }
        break;
    }
}

static void run_step(const struct rule *rule, struct rule_state *state, const struct rule_step *step, uint32_t now,
    const char *name)
{
    switch (step->action) {
    case RULE_PIN:
        state->blinking = state->blinking && state->blink_gpio != step->gpio;
        board_pin_set(step->gpio, step->on);
        break;
    case RULE_TOGGLE:
        state->blinking = state->blinking && state->blink_gpio != step->gpio;
        board_pin_set(step->gpio, !board_pin_is_on(step->gpio));
        break;
    case RULE_BLINK:
        state->blinking = true;
        state->blink_on = false;
        state->blink_gpio = step->gpio;
        state->blink_ms = step->arg;
        state->blink_next = now;
        break;
    case RULE_SLEEP:
        state->sleeping = true;
        state->wake = now + step->arg;
        break;
    case RULE_NOTIFY:
        events_add_text(name, rule->text + step->arg);
        break;
    case RULE_CALL:
        if (!runtime_run_function(step->arg)) {
            state->step = state->end; /* the rest needs it */
        }
        break;
    }
}

void rule_state_init(const struct rule *rule, struct rule_state *state, uint32_t now)
{
    memset(state, 0, sizeof(*state));
    state->active = RULE_START;
    state->next = now + (rule->kind == RULE_AFTER ? rule->period_ms : 0);
}

static bool is_busy(const struct rule_state *state)
{
    return state->step < state->end || state->blinking;
}

bool rule_read(const struct rule *rule, struct rule_state *state)
{
    size_t num = 0;

    for (size_t i = 0; i < rule->num_branches; i++) {
        num += rule->branch[i].num_terms;
    }
    for (size_t i = 0; i < num; i++) {
        const struct rule_term *t = &rule->term[i];

        if (!(t->is_call ? runtime_function_value(t->input, &state->value[i])
                         : runtime_input_value(t->input, &state->value[i]))) {
            return false;
        }
    }
    return true;
}

bool rule_run(const struct rule *rule, struct rule_state *state, uint32_t now, const char *name)
{
    check(rule, state, now);
    if (state->sleeping && reached(now, state->wake)) {
        state->sleeping = false;
    }
    while (!state->sleeping && state->step < state->end) {
        run_step(rule, state, &rule->step[state->step++], now, name);
    }
    if (state->blinking && reached(now, state->blink_next)) {
        state->blink_on = !state->blink_on;
        board_pin_set(state->blink_gpio, state->blink_on);
        state->blink_next = now + state->blink_ms;
    }
    return !(state->over || (rule->kind == RULE_AFTER && state->active == 0)) || state->sleeping || is_busy(state);
}
