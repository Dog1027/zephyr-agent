#include "runtime.h"

#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "board.h"
#include "builtins.h"
#include "clock.h"
#include "crash.h"
#include "events.h"
#include "isa.h"

#define LOOP_STACK_SIZE 3072 /* the called firmware functions use it as well */
#define LOOP_PRIORITY   K_PRIO_PREEMPT(1)
#define RUN_PRIORITY    K_PRIO_COOP(0) /* while a function runs, for exact times. Interrupts still come. */

BUILD_ASSERT(RUNTIME_TIMEOUT == ISA_TIMEOUT);

/* volatile: every store must reach RAM before the code is executed */
static volatile uint32_t code[RUNTIME_ENTRIES][FASM_MAX_WORDS] __aligned(16);

struct function {
    bool used;
    uint32_t gpio_used;
    uint32_t inputs_in;
    uint32_t vars_in;
    uint32_t vars_out;
    struct fn_ctx ctx;
};
static struct function functions[RUNTIME_ENTRIES];
#define ONCE (RUNTIME_ENTRIES - 1) /* for runtime_call_function() */

struct active_rule {
    bool used;
    bool disabled;
    bool waiting;
    char name[FASM_MAX_NAME + 1];
    uint32_t gpio_used; /* with those of its functions, as the following */
    uint32_t inputs_in;
    uint32_t vars_in;
    uint32_t vars_out;
    uint8_t fails_in_a_row;
    uint32_t runs;
    uint32_t fails;
    int32_t last_fail;
    struct rule rule;
    struct rule_state state;
};
static struct active_rule rules[RUNTIME_MAX_RULES];
static struct active_rule *running;

/* Shared values. A name stays as long as a rule uses it, even without one that writes it. */
static fasm_vars var_names;
static int32_t var_values[FASM_MAX_VARS];
static uint32_t vars_valid;

/* Held by the loop during a whole round, so everything above only changes between two rounds.
 * Never held while assembling: that and all changes are done by the main thread.
 */
static K_MUTEX_DEFINE(lock);

static K_THREAD_STACK_DEFINE(loop_stack, LOOP_STACK_SIZE);
static struct k_thread loop_thread;

/* --- Running a function --- */

/* Returns 0, the N of fail or RUNTIME_TIMEOUT */
static int32_t run(int index)
{
    struct function *p = &functions[index];
    int priority = k_thread_priority_get(k_current_get());
    int32_t ret;

    p->ctx.time_ms = (int32_t)k_uptime_get();
    for (size_t i = 0; i < NUM_INPUTS; i++) {
        inputs_get(i, &p->ctx.in[i]);
    }
    for (size_t i = 0; i < NUM_PINS; i++) {
        p->ctx.pin[i] = board_pin_is_on(pins[i].gpio);
    }
    for (size_t i = 0; i < FASM_MAX_VARS; i++) {
        p->ctx.var[i] = (vars_valid & BIT(i)) != 0 ? var_values[i] : FN_NO_VALUE;
    }

    crash_enter((size_t)index);
    k_thread_priority_set(k_current_get(), RUN_PRIORITY);
    builtins_begin();
    ret = isa_call(PORT_EXEC_ADDR(code[index]), &p->ctx);
    k_thread_priority_set(k_current_get(), priority);
    board_watchdog_feed();
    crash_leave();
    return ret;
}

bool runtime_run_function(int index)
{
    const struct function *p = &functions[index];
    int32_t ret = run(index);

    running->runs++;
    if (ret != 0) {
        running->fails++;
        running->fails_in_a_row++;
        running->last_fail = ret;
        return false;
    }
    running->fails_in_a_row = 0;
    for (size_t i = 0; i < FASM_MAX_VARS; i++) {
        if ((p->vars_out & BIT(i)) != 0 && p->ctx.var[i] != FN_NO_VALUE) {
            var_values[i] = p->ctx.var[i];
            vars_valid |= BIT(i);
        }
    }
    return true;
}

/* --- Rules --- */

static struct active_rule *find(const char *name)
{
    for (size_t i = 0; i < ARRAY_SIZE(rules); i++) {
        if (rules[i].used && strcmp(rules[i].name, name) == 0) {
            return &rules[i];
        }
    }
    return NULL;
}

/* After a rule started or ended: values that nobody writes any more, names that nobody uses, and the
 * inputs that must be read
 */
static void update_used(void)
{
    uint32_t used = 0, written = 0, inputs_in = 0;

    for (size_t i = 0; i < ARRAY_SIZE(rules); i++) {
        if (rules[i].used) {
            used |= rules[i].vars_in | rules[i].vars_out;
            written |= rules[i].disabled ? 0 : rules[i].vars_out;
            inputs_in |= rules[i].disabled ? 0 : rules[i].inputs_in;
        }
    }
    inputs_use(inputs_in);
    vars_valid &= written;
    for (size_t i = 0; i < FASM_MAX_VARS; i++) {
        if ((used & BIT(i)) == 0) {
            var_names[i][0] = '\0';
        }
    }
}

static void free_functions(const struct rule *rule)
{
    for (size_t i = 0; i < RULE_MAX_STEPS; i++) {
        if (rule->step[i].action == RULE_CALL) {
            functions[rule->step[i].arg].used = false;
        }
    }
}

static void end(struct active_rule *r)
{
    board_pins_off(r->gpio_used);
    free_functions(&r->rule);
    events_forget(r->name);
    r->used = false;
}

/* Whether all that it reads is known. Otherwise, it waits with its pins off, so that they do not stay on
 * because of an old value.
 */
static bool has_values(struct active_rule *r)
{
    struct clock_time now;
    bool missing = (r->vars_in & ~vars_valid) != 0 || (r->rule.needs_clock && !clock_get(&now));

    for (size_t i = 0; i < NUM_INPUTS; i++) {
        int32_t value;

        missing |= (r->inputs_in & BIT(i)) != 0 && !inputs_get(i, &value);
    }
    if (missing && !r->waiting) {
        board_pins_off(r->gpio_used);
        rule_state_init(&r->rule, &r->state, k_uptime_get_32());
    }
    r->waiting = missing;
    return !missing;
}

static void run_round(void)
{
    for (size_t i = 0; i < ARRAY_SIZE(rules); i++) {
        struct active_rule *r = &rules[i];

        if (!r->used || r->disabled || !has_values(r)) {
            continue;
        }
        running = r;
        if (!rule_run(&r->rule, &r->state, k_uptime_get_32(), r->name)) {
            free_functions(&r->rule); /* finished: its pins stay as they are */
            r->used = false;
            update_used();
        }
        running = NULL;
        if (r->fails_in_a_row >= RUNTIME_MAX_FAILS) {
            r->disabled = true;
            board_pins_off(r->gpio_used);
            update_used();
            events_add(EVENT_STOPPED, r->name, r->last_fail);
        }
    }
}

static void loop(void *p1, void *p2, void *p3)
{
    int64_t next = k_uptime_get();

    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    while (true) {
        int64_t now, end;

        k_mutex_lock(&lock, K_FOREVER);
        now = k_uptime_get();
        run_round();
        k_mutex_unlock(&lock);
        board_watchdog_feed();

        /* After a long round, a pause of the same length: otherwise, functions with long loops
         * would leave no time for the console
         */
        end = k_uptime_get();
        next = MAX(next + RUNTIME_ROUND_MS, end + (end - now));
        k_sleep(K_TIMEOUT_ABS_MS(next));
    }
}

/* --- Starting and stopping, by the main thread --- */

static enum fasm_err assemble(const char *src, size_t len, struct fasm *as)
{
    struct fasm_env env = names_env;

    env.vars = &var_names;
    return fasm_assemble(as, &env, src, len);
}

static void install(size_t index, const struct fasm *as)
{
    struct function *p = &functions[index];

    for (size_t i = 0; i < as->num_words; i++) {
        code[index][i] = as->code[i];
    }
    isa_sync_code();
    memset(p, 0, sizeof(*p));
    p->used = true;
    p->gpio_used = as->gpio_used;
    p->inputs_in = names_inputs(as);
    p->vars_in = as->vars_in;
    p->vars_out = as->vars_out;
    crash_set_name(index, as->name);
}

enum runtime_err runtime_check_function(const char *src, size_t len, struct fasm *as)
{
    return assemble(src, len, as) == FASM_OK ? RUNTIME_OK : RUNTIME_E_ASM;
}

enum runtime_err runtime_call_function(const char *src, size_t len, const int32_t args[FN_NUM_STATE], struct fasm *as,
    struct runtime_info *result)
{
    struct function *p = &functions[ONCE];
    enum runtime_err err = RUNTIME_E_NO_VALUE;

    if (assemble(src, len, as) != FASM_OK) {
        return RUNTIME_E_ASM;
    }
    if (!inputs_read(names_inputs(as))) {
        return RUNTIME_E_NO_VALUE;
    }
    k_mutex_lock(&lock, K_FOREVER); /* so the rules wait until it is finished */
    if ((as->vars_in & ~vars_valid) == 0) {
        install(ONCE, as);
        memcpy(p->ctx.s, args, sizeof(p->ctx.s));
        memset(result, 0, sizeof(*result));
        strcpy(result->name, as->name);
        result->last_fail = run(ONCE);
        memcpy(result->s, p->ctx.s, sizeof(result->s));
        memcpy(result->var, p->ctx.var, sizeof(result->var));
        p->used = false;
        err = RUNTIME_OK;
    }
    k_mutex_unlock(&lock);
    return err;
}

/* Assembles one and puts it into a free place. The loop does not see it before a rule uses it. */
static enum runtime_err add_function(const struct runtime_source *src, struct fasm *as, uint8_t *index)
{
    size_t i = 0;

    while (i < ONCE && functions[i].used) {
        i++;
    }
    if (i == ONCE) {
        return RUNTIME_E_FULL;
    }
    if (assemble(src->s, src->len, as) != FASM_OK) {
        return RUNTIME_E_ASM;
    }
    install(i, as);
    memcpy(var_names, as->vars, sizeof(var_names));
    *index = (uint8_t)i;
    return RUNTIME_OK;
}

enum runtime_err runtime_start_rule(const char *name, const struct rule *rule, const struct runtime_source *calls,
    size_t num_calls, struct fasm *as, size_t *failed)
{
    uint8_t index[RULE_MAX_CALLS];
    enum runtime_err err = RUNTIME_OK;
    struct active_rule *r;
    size_t n = 0, in_use = 0;
    uint32_t inputs_in = rule->inputs_in;

    k_mutex_lock(&lock, K_FOREVER);
    r = find(name);
    for (size_t i = 0; r == NULL && i < ARRAY_SIZE(rules); i++) {
        if (!rules[i].used) {
            r = &rules[i];
        }
    }
    k_mutex_unlock(&lock);
    if (r == NULL) {
        return RUNTIME_E_FULL;
    }

    for (n = 0; n < num_calls; n++) {
        err = add_function(&calls[n], as, &index[n]);
        if (err != RUNTIME_OK) {
            *failed = n;
            break;
        }
        inputs_in |= functions[index[n]].inputs_in;
    }
    if (err == RUNTIME_OK) {
        inputs_read(inputs_in); /* now, so that it does not start with waiting */
    }

    k_mutex_lock(&lock, K_FOREVER);
    for (size_t i = 0; i < ONCE; i++) {
        in_use += functions[i].used;
    }
    for (size_t i = 0; r->used && i < RULE_MAX_STEPS; i++) {
        in_use -= r->rule.step[i].action == RULE_CALL;
    }
    if (err == RUNTIME_OK && in_use > RUNTIME_MAX_FUNCTIONS) {
        err = RUNTIME_E_FULL;
    }
    if (err == RUNTIME_OK) {
        if (r->used) {
            end(r);
        }
        memset(r, 0, sizeof(*r));
        strncpy(r->name, name, sizeof(r->name) - 1);
        r->rule = *rule;
        r->gpio_used = rule->gpio_used;
        r->inputs_in = inputs_in;
        r->vars_in = rule->vars_in;
        for (size_t i = 0; i < num_calls; i++) {
            const struct function *p = &functions[index[i]];

            r->gpio_used |= p->gpio_used;
            r->vars_in |= p->vars_in;
            r->vars_out |= p->vars_out;
        }
        r->vars_in &= ~r->vars_out;
        for (size_t i = 0; i < RULE_MAX_STEPS; i++) {
            if (r->rule.step[i].action == RULE_CALL) {
                r->rule.step[i].arg = index[r->rule.step[i].arg];
            }
        }
        rule_state_init(&r->rule, &r->state, k_uptime_get_32());
        r->used = true;
    }
    else {
        while (n > 0) {
            functions[index[--n]].used = false;
        }
    }
    update_used();
    k_mutex_unlock(&lock);
    return err;
}

enum runtime_err runtime_stop_rule(const char *name)
{
    struct active_rule *r;

    k_mutex_lock(&lock, K_FOREVER);
    r = find(name);
    if (r != NULL) {
        end(r);
        update_used();
    }
    k_mutex_unlock(&lock);
    return r != NULL ? RUNTIME_OK : RUNTIME_E_NOT_FOUND;
}

/* --- Inputs --- */

enum { INPUT_TIME_MS = NUM_INPUTS, INPUT_CLOCK, INPUT_PINS, INPUT_VARS = INPUT_PINS + NUM_PINS };

int runtime_find_input(const char *name)
{
    for (int i = 0; i < NUM_INPUTS; i++) {
        if (strcmp(name, inputs[i].name) == 0) {
            return i;
        }
    }
    if (strcmp(name, "time_ms") == 0) {
        return INPUT_TIME_MS;
    }
    if (strcmp(name, "clock") == 0) {
        return INPUT_CLOCK;
    }
    for (int i = 0; i < NUM_PINS; i++) {
        if (strcmp(name, pins[i].name) == 0) {
            return INPUT_PINS + i;
        }
    }
    for (int i = 0; name[0] != '\0' && i < FASM_MAX_VARS; i++) {
        if (strcmp(name, var_names[i]) == 0) {
            return INPUT_VARS + i;
        }
    }
    return -1;
}

uint32_t runtime_input_vars(int input)
{
    return input >= INPUT_VARS ? BIT(input - INPUT_VARS) : 0;
}

int32_t runtime_input_value(int input)
{
    struct clock_time now;
    int32_t value = 0;

    if (input >= INPUT_VARS) {
        return var_values[input - INPUT_VARS];
    }
    if (input >= INPUT_PINS) {
        return board_pin_is_on(pins[input - INPUT_PINS].gpio);
    }
    if (input == INPUT_CLOCK) {
        clock_get(&now);
        return now.minute;
    }
    if (input == INPUT_TIME_MS) {
        return (int32_t)k_uptime_get();
    }
    inputs_get((size_t)input, &value);
    return value;
}

void runtime_input_names(char *buf, size_t cap)
{
    size_t n = 0;

    buf[0] = '\0';
    for (size_t i = 0; i < NUM_INPUTS; i++) {
        n += snprintf(buf + MIN(n, cap), cap - MIN(n, cap), " %s", inputs[i].name);
    }
    n += snprintf(buf + MIN(n, cap), cap - MIN(n, cap), " clock");
    for (size_t i = 0; i < NUM_PINS; i++) {
        n += snprintf(buf + MIN(n, cap), cap - MIN(n, cap), " %s", pins[i].name);
    }
    for (size_t i = 0; i < FASM_MAX_VARS; i++) {
        if (var_names[i][0] != '\0') {
            n += snprintf(buf + MIN(n, cap), cap - MIN(n, cap), " %s", var_names[i]);
        }
    }
}

/* --- Status --- */

const char *runtime_running(void)
{
    return running != NULL ? running->name : "call";
}

bool runtime_get_rule(size_t i, struct runtime_info *info)
{
    const struct active_rule *r = &rules[i];
    bool used;

    k_mutex_lock(&lock, K_FOREVER);
    used = r->used;
    if (used) {
        memset(info, 0, sizeof(*info));
        memcpy(info->name, r->name, sizeof(info->name));
        info->kind = r->rule.kind;
        info->period_ms = r->rule.period_ms;
        info->once = r->rule.once || (r->rule.kind == RULE_AFTER && r->rule.period_ms > 0);
        info->disabled = r->disabled;
        info->waiting = r->waiting && !r->disabled;
        info->inputs_in = r->inputs_in;
        info->vars_in = r->vars_in;
        info->gpio_used = r->gpio_used;
        info->runs = r->runs;
        info->fails = r->fails;
        info->last_fail = r->last_fail;
        for (size_t k = 0; k < RULE_MAX_STEPS; k++) {
            if (r->rule.step[k].action == RULE_CALL) {
                memcpy(info->s, functions[r->rule.step[k].arg].ctx.s, sizeof(info->s));
                break;
            }
        }
    }
    k_mutex_unlock(&lock);
    return used;
}

bool runtime_find_rule(const char *name, struct runtime_info *info)
{
    for (size_t i = 0; i < RUNTIME_MAX_RULES; i++) {
        if (runtime_get_rule(i, info) && strcmp(info->name, name) == 0) {
            return true;
        }
    }
    return false;
}

bool runtime_get_var(size_t i, struct runtime_var *var)
{
    bool used;

    memset(var, 0, sizeof(*var));
    k_mutex_lock(&lock, K_FOREVER);
    used = var_names[i][0] != '\0';
    memcpy(var->name, var_names[i], sizeof(var->name));
    var->valid = (vars_valid & BIT(i)) != 0;
    var->value = var_values[i];
    for (size_t k = 0; k < ARRAY_SIZE(rules); k++) {
        if (rules[k].used && !rules[k].disabled && (rules[k].vars_out & BIT(i)) != 0) {
            memcpy(var->writer, rules[k].name, sizeof(var->writer));
        }
    }
    k_mutex_unlock(&lock);
    return used;
}

int runtime_init(void)
{
    int ret = board_watchdog_start();

    if (ret != 0) {
        return ret;
    }
    k_thread_create(&loop_thread, loop_stack, K_THREAD_STACK_SIZEOF(loop_stack), loop, NULL, NULL,
        NULL, LOOP_PRIORITY, 0, K_NO_WAIT);
    k_thread_name_set(&loop_thread, "rules");
    return 0;
}

#ifdef CONFIG_APP_SELFTEST

size_t runtime_functions_used(void)
{
    size_t n = 0;

    k_mutex_lock(&lock, K_FOREVER);
    for (size_t i = 0; i < ARRAY_SIZE(functions); i++) {
        n += functions[i].used;
    }
    k_mutex_unlock(&lock);
    return n;
}

void runtime_inject(const char *name, const uint32_t *words, size_t num_words)
{
    static struct fasm as;
    static struct rule rule = {
        .kind = RULE_EVERY, .period_ms = 10, .num_branches = 1, .branch[0].num_steps = 1, .step[0].action = RULE_CALL,
    };

    memset(&as, 0, sizeof(as));
    strncpy(as.name, name, sizeof(as.name) - 1);
    memcpy(as.code, words, num_words * sizeof(*words));
    as.num_words = num_words;
    k_mutex_lock(&lock, K_FOREVER);
    install(0, &as);
    memset(&rules[0], 0, sizeof(rules[0]));
    strncpy(rules[0].name, name, sizeof(rules[0].name) - 1);
    rules[0].rule = rule;
    rule_state_init(&rules[0].rule, &rules[0].state, k_uptime_get_32());
    rules[0].used = true;
    k_mutex_unlock(&lock);
}

#endif
