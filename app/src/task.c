#include "task.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <zephyr/sys/util.h>

#include "board.h"
#include "clock.h"
#include "events.h"
#include "names.h"
#include "runtime.h"

enum { TASK_START = -2, TASK_NONE = -1 };
enum { OP_GT, OP_GE, OP_LT, OP_LE, OP_EQ, OP_NE };

/* --- Parser --- */

struct parser {
    struct task *task;
    struct task_calls *calls;
    const char *p;
    char word[40]; /* the current one, empty at the end */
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

static bool term(struct parser *ps, bool or_before)
{
    struct task *task = ps->task;
    struct task_term *t = &task->term[ps->num_terms];
    char name[sizeof(ps->word)];
    int input = runtime_input(ps->word);
    char *end;

    if (ps->num_terms == TASK_MAX_TERMS) {
        return fail(ps, "more than %d comparisons", TASK_MAX_TERMS);
    }
    if (input < 0) {
        char names[160];

        runtime_input_names(names, sizeof(names));
        return fail(ps, "there is no input '%s', only%s. Others are provided with the command input", ps->word, names);
    }
    *t = (struct task_term){ .input = (uint8_t)input, .or_before = or_before };
    task->vars_in |= runtime_input_vars(input);
    task->needs_clock |= strcmp(ps->word, "clock") == 0;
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
        t->value = is(ps, "on");
    }
    else if (clock_parse(ps->word) >= 0) {
        t->value = clock_parse(ps->word);
    }
    else {
        t->value = (int32_t)strtol(ps->word, &end, 10);
        if (end == ps->word || *end != '\0') {
            return fail(ps, "'%s' must be a whole number to compare %s with", ps->word, name);
        }
    }
    next(ps);
    return true;
}

static bool condition(struct parser *ps, size_t branch)
{
    struct task *task = ps->task;
    bool or_before = false;

    task->branch[branch].first_term = ps->num_terms;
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
    task->branch[branch].num_terms = ps->num_terms - task->branch[branch].first_term;
    return !accept(ps, "for") || duration(ps, "for", &task->branch[branch].for_ms);
}

/* What separates actions, or comes after them */
static bool is_end(const struct parser *ps)
{
    return ps->word[0] == '\0' || is(ps, ";") || is(ps, "else") || is(ps, "until");
}

/* The text as it was written, without quotes around it */
static bool notification(struct parser *ps, struct task_step *step)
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
    if (ps->text_used + len + 1 > sizeof(ps->task->text)) {
        return fail(ps, "the texts of notify are longer than %d bytes", TASK_MAX_TEXT - 1);
    }
    step->arg = ps->text_used;
    memcpy(ps->task->text + ps->text_used, start, len); /* the rest is 0 */
    ps->text_used += len + 1;
    return true;
}

static bool pin_action(struct parser *ps, struct task_step *step)
{
    const struct fasm_pin *pin = names_find_pin(ps->word);

    if (pin == NULL || pin->input) {
        return fail(ps, pin == NULL ? "there is no pin '%s'" : "%s is an input and cannot be switched", ps->word);
    }
    step->gpio = pin->gpio;
    ps->task->gpio_used |= BIT(pin->gpio);
    next(ps);
    step->on = is(ps, "on");
    if (is(ps, "on") || is(ps, "off")) {
        next(ps);
        return true;
    }
    if (accept(ps, "toggle")) {
        step->action = TASK_TOGGLE;
        return true;
    }
    if (!accept(ps, "blink")) {
        return fail(ps, "'%s' must be on, off, toggle or blink MS", ps->word);
    }
    step->action = TASK_BLINK;
    step->arg = strtoul(ps->word, NULL, 10);
    if (step->arg < 20 || step->arg > 60 * 60 * 1000) {
        return fail(ps, "'%s' must be the milliseconds for blink, at least 20", ps->word);
    }
    next(ps);
    return true;
}

/* A program, or a function of the firmware with numbers. Whether it exists is checked later. */
static bool call_action(struct parser *ps, struct task_step *step)
{
    struct task_call *call = &ps->calls->call[ps->calls->num];

    if (ps->calls->num == TASK_MAX_CALLS) {
        return fail(ps, "more than %d call", TASK_MAX_CALLS);
    }
    if (is_end(ps) || strlen(ps->word) >= sizeof(call->name)) {
        return fail(ps, "call needs the name of a program here, not '%s'", ps->word);
    }
    strcpy(call->name, ps->word);
    next(ps);
    while (!is_end(ps) && !is(ps, "&&")) {
        char *end;

        if (call->num_args == ARRAY_SIZE(call->args)) {
            return fail(ps, "too many numbers for call %s", call->name);
        }
        call->args[call->num_args] = (int32_t)strtoll(ps->word, &end, strncmp(ps->word, "0x", 2) == 0 ? 16 : 10);
        if (names_find_pin(ps->word) != NULL) {
            call->args[call->num_args] = names_find_pin(ps->word)->gpio;
        }
        else if (end == ps->word || *end != '\0') {
            return fail(ps, "'%s' is not a number: decimal, or hexadecimal with 0x", ps->word);
        }
        call->num_args++;
        next(ps);
    }
    step->action = TASK_CALL;
    step->arg = ps->calls->num++;
    return true;
}

static bool actions(struct parser *ps, size_t branch)
{
    struct task *task = ps->task;

    task->branch[branch].first_step = ps->num_steps;
    do {
        struct task_step *step = &task->step[ps->num_steps];

        if (is_end(ps) && ps->num_steps > task->branch[branch].first_step) {
            break; /* ; at the end */
        }
        if (ps->num_steps == TASK_MAX_STEPS) {
            return fail(ps, "more than %d actions", TASK_MAX_STEPS);
        }
        *step = (struct task_step){ .action = TASK_PIN };
        if (accept(ps, "pin")) {
            if (!pin_action(ps, step)) {
                return false;
            }
        }
        else if (accept(ps, "sleep")) {
            step->action = TASK_SLEEP;
            if (!duration(ps, "sleep", &step->arg)) {
                return false;
            }
        }
        else if (accept(ps, "notify")) {
            step->action = TASK_NOTIFY;
            if (!notification(ps, step)) {
                return false;
            }
        }
        else if (accept(ps, "call")) {
            if (!call_action(ps, step)) {
                return false;
            }
        }
        else if (is(ps, "when")) {
            return fail(ps, "a rule with when is checked all the time, so do not use '%s' after do: rule NAME when CONDITION "
                            "[for SECONDS] do ACTIONS [else ACTIONS]", ps->word);
        }
        else {
            return fail(ps, "'%s' is not possible here. The actions are pin PIN on|off|toggle, pin PIN blink MS, sleep "
                            "SECONDS, notify TEXT and call PROGRAM, separated by ;", ps->word);
        }
        ps->num_steps++;
    } while (accept(ps, ";") || accept(ps, "&&"));
    task->branch[branch].num_steps = ps->num_steps - task->branch[branch].first_step;
    return true;
}

static bool expect_do(struct parser *ps)
{
    return accept(ps, "do") || accept(ps, "then") || fail(ps, "'%s' comes where do and the actions must be", ps->word);
}

static bool parse_when(struct parser *ps)
{
    struct task *task = ps->task;
    size_t n = 0;

    while (true) {
        if (n == TASK_MAX_BRANCHES) {
            return fail(ps, "more than %d cases", TASK_MAX_BRANCHES);
        }
        if (!condition(ps, n) || !expect_do(ps) || !actions(ps, n)) {
            return false;
        }
        n++;
        if (n == 1 && accept(ps, "until")) {
            task->kind = TASK_UNTIL;
            if (!condition(ps, 1) || !expect_do(ps) || !actions(ps, 1)) {
                return false;
            }
            n = 2;
            break;
        }
        if (!accept(ps, "else")) {
            break;
        }
        if (!accept(ps, "when") && !accept(ps, "if")) {
            accept(ps, "do");
            if (n == TASK_MAX_BRANCHES) {
                return fail(ps, "more than %d cases", TASK_MAX_BRANCHES);
            }
            if (!actions(ps, n)) {
                return false;
            }
            n++;
            break;
        }
    }
    task->num_branches = (uint8_t)n;
    return true;
}

static bool parse_timed(struct parser *ps)
{
    struct task *task = ps->task;
    uint32_t total = 0;

    if (!duration(ps, "it", &task->period_ms) || !expect_do(ps) || !actions(ps, 0)) {
        return false;
    }
    task->num_branches = 1;
    for (size_t i = 0; i < ps->num_steps; i++) {
        total += task->step[i].action == TASK_SLEEP ? task->step[i].arg : 0;
    }
    if (task->kind == TASK_EVERY && (task->period_ms < 10 || total > task->period_ms)) {
        return fail(ps, "the time for every must be at least as long as all sleep together, and at least 10ms. For something "
                        "that happens only once, use after instead of every");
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
    struct task *task = ps->task;

    while (clock_parse(ps->word) >= 0) {
        if (task->num_times == TASK_MAX_TIMES) {
            return fail(ps, "more than %d times", TASK_MAX_TIMES);
        }
        task->minute[task->num_times++] = (uint16_t)clock_parse(ps->word);
        next(ps);
    }
    if (task->num_times == 0) {
        return fail(ps, "'%s' must be a time of the day such as 07:00", ps->word);
    }
    if (accept(ps, "once")) {
        if (task->num_times > 1) {
            return fail(ps, "once needs a single time");
        }
        task->once = true;
    }
    if (accept(ps, "daily") || is(ps, "do")) {
        task->days = 0x7F;
    }
    while (weekday(ps->word) >= 0) {
        const char *dash = strchr(ps->word, '-');
        int day = weekday(ps->word), last = dash != NULL ? weekday(dash + 1) : day;

        if (last < 0) {
            break;
        }
        task->days |= BIT(day);
        while (day != last) {
            day = (day + 1) % 7;
            task->days |= BIT(day);
        }
        next(ps);
    }
    if (!expect_do(ps) || !actions(ps, 0)) {
        return false;
    }
    if (task->days == 0) {
        return fail(ps, "the days must be for example mon,wed or mon-fri");
    }
    task->num_branches = 1;
    task->needs_clock = true;
    return true;
}

bool task_parse(struct task *task, struct task_calls *calls, const char *text, char *error, size_t cap)
{
    struct parser ps = { .task = task, .calls = calls, .p = text, .error = error, .cap = cap };
    bool ok;

    memset(task, 0, sizeof(*task));
    memset(calls, 0, sizeof(*calls));
    next(&ps);
    if (accept(&ps, "when") || accept(&ps, "if")) {
        task->kind = TASK_WHEN;
        ok = parse_when(&ps);
    }
    else if (accept(&ps, "every")) {
        task->kind = TASK_EVERY;
        ok = parse_timed(&ps);
    }
    else if (accept(&ps, "at")) {
        task->kind = TASK_AT;
        ok = parse_at(&ps);
    }
    else if (accept(&ps, "after")) {
        task->kind = TASK_AFTER;
        ok = parse_timed(&ps);
    }
    else {
        return fail(&ps, "NAME must be a single word. After it comes when CONDITION, every SECONDS, at HH:MM or after SECONDS, not '%s'", ps.word);
    }
    if (ok && task->kind != TASK_WHEN && task->kind != TASK_UNTIL && (is(&ps, "else") || is(&ps, "when"))) {
        return fail(&ps, "'%s' is only possible in a rule with when: rule NAME when CONDITION do ACTIONS else ACTIONS", ps.word);
    }
    return ok && (ps.word[0] == '\0' || fail(&ps, "'%s' is not expected there. Actions are separated by ;", ps.word));
}

/* --- Running --- */

static bool reached(uint32_t now, uint32_t time)
{
    return (int32_t)(now - time) >= 0;
}

static bool compare(uint8_t op, int32_t a, int32_t b)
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

static bool is_true(const struct task *task, size_t branch)
{
    bool result = false, all = true;

    for (size_t i = 0; i < task->branch[branch].num_terms; i++) {
        const struct task_term *t = &task->term[task->branch[branch].first_term + i];

        if (t->or_before) {
            result |= all;
            all = true;
        }
        all = all && compare(t->op, runtime_input_value(t->input), t->value);
    }
    return result || all;
}

/* True for as long as it must be */
static bool is_due(const struct task *task, struct task_state *state, size_t branch, uint32_t now)
{
    if (!is_true(task, branch)) {
        state->held &= ~BIT(branch);
        return false;
    }
    if ((state->held & BIT(branch)) == 0) {
        state->held |= BIT(branch);
        state->since[branch] = now;
    }
    return now - state->since[branch] >= task->branch[branch].for_ms;
}

static void begin(const struct task *task, struct task_state *state, size_t branch)
{
    state->step = task->branch[branch].first_step;
    state->end = state->step + task->branch[branch].num_steps;
    state->sleeping = false;
    state->blinking = false;
}

/* The branch that counts now, TASK_NONE without else */
static int find_branch(const struct task *task, struct task_state *state, uint32_t now)
{
    int found = TASK_NONE;

    for (size_t i = 0; i < task->num_branches; i++) {
        /* All of them, for the times */
        if ((task->branch[i].num_terms == 0 || is_due(task, state, i, now)) && found == TASK_NONE) {
            found = (int)i;
        }
    }
    return found;
}

/* Once in each of the minutes. Not in the one in which the rule was made: then it is over. */
static bool is_time(const struct task *task, struct task_state *state)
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
    for (size_t i = 0; i < task->num_times; i++) {
        if (task->minute[i] == now.minute && (task->days & BIT(now.weekday)) != 0) {
            return true;
        }
    }
    return false;
}

static void check(const struct task *task, struct task_state *state, uint32_t now)
{
    int branch;

    switch (task->kind) {
    case TASK_WHEN:
        branch = find_branch(task, state, now);
        if (branch != state->active) {
            /* Without else, the actions go on when the condition is no longer true */
            if (branch != TASK_NONE) {
                begin(task, state, (size_t)branch);
            }
            state->active = (int8_t)branch;
        }
        break;
    case TASK_UNTIL:
        branch = state->active == 0 ? 1 : 0;
        if (is_due(task, state, (size_t)branch, now)) {
            begin(task, state, (size_t)branch);
            state->active = (int8_t)branch;
            state->held = 0;
        }
        break;
    case TASK_EVERY:
        if (reached(now, state->next)) {
            begin(task, state, 0);
            state->next += task->period_ms;
            if (reached(now, state->next)) { /* late by a whole period: skip, do not catch up */
                state->next = now + task->period_ms;
            }
        }
        break;
    case TASK_AT:
        if (!state->over && is_time(task, state)) {
            begin(task, state, 0);
            state->over = task->once;
        }
        break;
    case TASK_AFTER:
        if (state->active != 0 && reached(now, state->next)) {
            begin(task, state, 0);
            state->active = 0;
        }
        break;
    }
}

static void run_step(const struct task *task, struct task_state *state, const struct task_step *step, uint32_t now,
    const char *name)
{
    switch (step->action) {
    case TASK_PIN:
        state->blinking = state->blinking && state->blink_gpio != step->gpio;
        board_pin_set(step->gpio, step->on);
        break;
    case TASK_TOGGLE:
        state->blinking = state->blinking && state->blink_gpio != step->gpio;
        board_pin_set(step->gpio, !board_pin_is_on(step->gpio));
        break;
    case TASK_BLINK:
        state->blinking = true;
        state->blink_on = false;
        state->blink_gpio = step->gpio;
        state->blink_ms = step->arg;
        state->blink_next = now;
        break;
    case TASK_SLEEP:
        state->sleeping = true;
        state->wake = now + step->arg;
        break;
    case TASK_NOTIFY:
        events_add_text(name, task->text + step->arg);
        break;
    case TASK_CALL:
        if (!runtime_run_program((int)step->arg)) {
            state->step = state->end; /* the rest needs it */
        }
        break;
    }
}

void task_init(const struct task *task, struct task_state *state, uint32_t now)
{
    memset(state, 0, sizeof(*state));
    state->active = TASK_START;
    state->next = now + (task->kind == TASK_AFTER ? task->period_ms : 0);
}

static bool is_busy(const struct task_state *state)
{
    return state->step < state->end || state->blinking;
}

bool task_run(const struct task *task, struct task_state *state, uint32_t now, const char *name)
{
    check(task, state, now);
    if (state->sleeping && reached(now, state->wake)) {
        state->sleeping = false;
    }
    while (!state->sleeping && state->step < state->end) {
        run_step(task, state, &task->step[state->step++], now, name);
    }
    if (state->blinking && reached(now, state->blink_next)) {
        state->blink_on = !state->blink_on;
        board_pin_set(state->blink_gpio, state->blink_on);
        state->blink_next = now + state->blink_ms;
    }
    return !(state->over || (task->kind == TASK_AFTER && state->active == 0)) || state->sleeping || is_busy(state);
}
