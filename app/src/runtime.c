#include "runtime.h"

#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "board.h"
#include "builtins.h"
#include "clock.h"
#include "crash.h"
#include "devices.h"
#include "events.h"
#include "isa.h"

#define RULE_STACK_SIZE 1536 /* with the called firmware functions; at most 750 measured on the ESP32-C6 */
#define RULE_PRIORITY   K_PRIO_PREEMPT(1)
#define RUN_PRIORITY    K_PRIO_COOP(0) /* while a function runs, for exact times. Interrupts still come. */

BUILD_ASSERT(RUNTIME_TIMEOUT == ISA_TIMEOUT);

/* volatile: every store must reach RAM before the code is executed */
static volatile uint32_t code[RUNTIME_ENTRIES][FASM_MAX_WORDS] __aligned(16);

struct function {
    bool used;
    uint32_t gpio_used;
    struct rule_call call; /* only of rules */
    struct fn_ctx ctx;
    int32_t args[FASM_MAX_ARGS];
    int32_t result;
    /* For conditions */
    int32_t value; /* the last result without a failure */
    bool valid;
    uint8_t misses; /* failures in a row */
    int64_t read_at; /* 0: never */
};
static struct function functions[RUNTIME_ENTRIES];
#define ONCE (RUNTIME_ENTRIES - 1) /* for runtime_call_function() */

/* Each has a thread of its own, so a slow one only delays itself */
struct active_rule {
    bool used;
    bool started; /* there is a thread, which may have ended by itself */
    struct k_thread thread;
    struct k_sem stop; /* given to end the thread */
    uint32_t began; /* see runtime_began() */
    bool disabled;
    bool waiting;
    char name[FASM_MAX_NAME + 1];
    uint8_t function[RULE_MAX_CALLS]; /* indexes, in the order of struct rule_calls */
    uint8_t num_functions;
    uint32_t gpio_used; /* with those of its functions */
    uint8_t fails_in_a_row;
    uint32_t runs;
    uint32_t fails;
    int32_t last_fail;
    struct rule rule;
    struct rule_state state;
};
static struct active_rule rules[RUNTIME_MAX_RULES];
static K_THREAD_STACK_ARRAY_DEFINE(stacks, RUNTIME_MAX_RULES, RULE_STACK_SIZE);

/* For the tables above. Only held for a short time, never while a rule or function
 * runs. Rules and functions are only added, replaced and stopped by the main thread; a rule can also
 * end by itself.
 */
static K_MUTEX_DEFINE(lock);

/* The rule whose thread this is, NULL for the main thread */
static struct active_rule *current(void)
{
    for (size_t i = 0; i < ARRAY_SIZE(rules); i++) {
        if (k_current_get() == &rules[i].thread) {
            return &rules[i];
        }
    }
    return NULL;
}

uint32_t *runtime_began(void)
{
    static uint32_t began_main;
    struct active_rule *r = current();

    return r != NULL ? &r->began : &began_main;
}

/* --- Running a function --- */

/* Returns 0, the N of fail or RUNTIME_TIMEOUT */
static int32_t run(size_t index)
{
    struct function *p = &functions[index];
    int priority = k_thread_priority_get(k_current_get());
    int32_t ret;

    p->ctx.time_ms = (int32_t)k_uptime_get();
    for (size_t i = 0; i < NUM_PINS; i++) {
        p->ctx.pin[i] = board_pin_is_on(pins[i].gpio);
    }

    crash_enter(index);
    k_thread_priority_set(k_current_get(), RUN_PRIORITY);
    builtins_begin();
    ret = isa_call(PORT_EXEC_ADDR(code[index]), &p->ctx, p->args, &p->result);
    k_thread_priority_set(k_current_get(), priority);
    crash_leave(index);
    return ret;
}

int32_t runtime_round(int64_t milli)
{
    return (int32_t)((milli + (milli < 0 ? -MILLI / 2 : MILLI / 2)) / MILLI);
}

/* Reads the arguments. False if one has no value now. */
static bool set_args(struct function *p)
{
    for (size_t i = 0; i < p->call.num_args; i++) {
        const struct rule_arg *arg = &p->call.arg[i];
        int64_t milli = 0;

        if (arg->is_input && !runtime_input_value(arg->value, &milli)) {
            return false;
        }
        p->args[i] = arg->is_input ? runtime_round(milli) : arg->value;
    }
    return true;
}

/* For the rule of this thread */
static bool run_for_rule(struct active_rule *r, size_t index)
{
    int32_t ret = run(index);

    r->runs++;
    if (ret != 0) {
        r->fails++;
        r->last_fail = ret;
    }
    return ret == 0;
}

bool runtime_run_function(size_t index)
{
    struct active_rule *r = current();

    if (!set_args(&functions[r->function[index]])) {
        return false;
    }
    if (!run_for_rule(r, r->function[index])) {
        r->fails_in_a_row++;
        return false;
    }
    r->fails_in_a_row = 0;
    return true;
}

bool runtime_function_value(size_t index, int64_t *milli)
{
    struct active_rule *r = current();
    struct function *p = &functions[r->function[index]];
    int64_t now = k_uptime_get();

    if (p->read_at == 0 || now - p->read_at >= RUNTIME_VALUE_MS) {
        p->read_at = now;
        if (run_for_rule(r, r->function[index])) {
            p->misses = 0;
            p->value = p->result;
            p->valid = true;
        }
        else if (++p->misses >= RUNTIME_MAX_FAILS) {
            p->valid = false;
        }
    }
    *milli = (int64_t)p->value * MILLI;
    return p->valid;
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

static void free_functions(const struct active_rule *r)
{
    for (size_t i = 0; i < r->num_functions; i++) {
        functions[r->function[i]].used = false;
    }
}

/* After its thread has ended */
static void end(struct active_rule *r)
{
    board_pins_off(r->gpio_used);
    free_functions(r);
    events_forget(r->name);
    r->used = false;
}

/* Reads what the conditions and the arguments of functions need, and returns whether all is known. Otherwise, it waits
 * with its pins off, so that they do not stay on because of an old value.
 */
static bool has_values(struct active_rule *r)
{
    struct clock_time now;
    bool missing = (r->rule.needs_clock && !clock_get(&now))
        || !rule_read(&r->rule, &r->state);

    for (size_t i = 0; !missing && i < r->num_functions; i++) {
        missing = !set_args(&functions[r->function[i]]);
    }

    if (missing && !r->waiting) {
        board_pins_off(r->gpio_used);
        rule_state_init(&r->rule, &r->state, k_uptime_get_32());
    }
    r->waiting = missing;
    return !missing;
}

static size_t count_rules(void)
{
    size_t n = 0;

    for (size_t i = 0; i < ARRAY_SIZE(rules); i++) {
        n += rules[i].used && !rules[i].disabled;
    }
    return n;
}

/* False if the rule has ended */
static bool run_round(struct active_rule *r)
{
    if (!has_values(r)) {
        return true;
    }
    if (!rule_run(&r->rule, &r->state, k_uptime_get_32(), r->name)) {
        k_mutex_lock(&lock, K_FOREVER);
        free_functions(r); /* finished: its pins stay as they are */
        r->used = false;
        k_mutex_unlock(&lock);
        return false;
    }
    if (r->fails_in_a_row >= RUNTIME_MAX_FAILS) {
        k_mutex_lock(&lock, K_FOREVER);
        r->disabled = true;
        board_pins_off(r->gpio_used);
        k_mutex_unlock(&lock);
        events_add(EVENT_STOPPED, r->name, r->last_fail);
        return false;
    }
    return true;
}

static void run_rule(void *p1, void *p2, void *p3)
{
    struct active_rule *r = p1;
    int64_t next = k_uptime_get();

    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    do {
        int64_t began = k_uptime_get(), now;

        if (!run_round(r)) {
            return;
        }
        /* After a long round, a longer pause: otherwise, rules with long loops would together leave
         * no time for the console
         */
        now = k_uptime_get();
        next = MAX(next + RUNTIME_ROUND_MS, now + (now - began) * (int64_t)count_rules());
    } while (k_sem_take(&r->stop, K_TIMEOUT_ABS_MS(next)) != 0);
}

/* The rule must be complete */
static void start_thread(struct active_rule *r)
{
    k_sem_init(&r->stop, 0, 1);
    r->started = true;
    k_thread_create(&r->thread, stacks[r - rules], K_THREAD_STACK_SIZEOF(stacks[0]), run_rule, r, NULL, NULL,
        RULE_PRIORITY, 0, K_NO_WAIT);
    k_thread_name_set(&r->thread, r->name); /* for debugging, if it is configured */
}

/* Waits until it has finished what it is doing. Without the lock, which it may need for that. */
static void stop_thread(struct active_rule *r)
{
    if (r->started) {
        k_sem_give(&r->stop);
        k_thread_join(&r->thread, K_FOREVER);
        r->started = false;
    }
}

/* --- Starting and stopping, by the main thread --- */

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
    crash_set_name(index, as->name);
}

enum runtime_err runtime_check_function(const char *src, size_t len, struct fasm *as)
{
    return fasm_assemble(as, &names_env, src, len) == FASM_OK ? RUNTIME_OK : RUNTIME_E_ASM;
}

enum runtime_err runtime_call_function(const char *src, size_t len, const int32_t args[FASM_MAX_ARGS], struct fasm *as,
    struct runtime_info *result)
{
    struct function *p = &functions[ONCE];

    if (fasm_assemble(as, &names_env, src, len) != FASM_OK) {
        return RUNTIME_E_ASM;
    }
    install(ONCE, as);
    memcpy(p->args, args, sizeof(p->args));
    memset(result, 0, sizeof(*result));
    strcpy(result->name, as->name);
    result->last_fail = run(ONCE);
    memcpy(result->s, p->ctx.s, sizeof(result->s));
    result->result = p->result;
    p->used = false;
    return RUNTIME_OK;
}

/* Assembles one and puts it into a free place, for the rule that is started next */
static enum runtime_err add_function(const struct runtime_source *src, struct fasm *as, uint8_t *index)
{
    size_t i = 0;

    while (i < ONCE && functions[i].used) {
        i++;
    }
    if (i == ONCE) {
        return RUNTIME_E_FULL;
    }
    if (fasm_assemble(as, &names_env, src->s, src->len) != FASM_OK) {
        return RUNTIME_E_ASM;
    }
    install(i, as);
    if (src->call != NULL) {
        functions[i].call = *src->call;
    }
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
    }

    k_mutex_lock(&lock, K_FOREVER);
    for (size_t i = 0; i < ONCE; i++) {
        in_use += functions[i].used;
    }
    in_use -= r->used ? r->num_functions : 0;
    if (err == RUNTIME_OK && in_use > RUNTIME_MAX_FUNCTIONS) {
        err = RUNTIME_E_FULL;
    }
    if (err == RUNTIME_OK) {
        k_mutex_unlock(&lock);
        stop_thread(r);
        k_mutex_lock(&lock, K_FOREVER);
        if (r->used) {
            end(r);
        }
        memset(r, 0, sizeof(*r));
        strncpy(r->name, name, sizeof(r->name) - 1);
        r->rule = *rule;
        r->gpio_used = rule->gpio_used;
        for (size_t i = 0; i < num_calls; i++) {
            r->function[i] = index[i];
            r->gpio_used |= functions[index[i]].gpio_used;
        }
        r->num_functions = (uint8_t)num_calls;
        rule_state_init(&r->rule, &r->state, k_uptime_get_32());
        r->used = true;
        start_thread(r);
    }
    else {
        while (n > 0) {
            functions[index[--n]].used = false;
        }
    }
    k_mutex_unlock(&lock);
    return err;
}

static struct function *find_function(const struct active_rule *r, const char *name)
{
    for (size_t i = 0; r->used && i < r->num_functions; i++) {
        if (strcmp(functions[r->function[i]].call.name, name) == 0) {
            return &functions[r->function[i]];
        }
    }
    return NULL;
}

const char *runtime_next_user(const char *function, size_t *i, const struct rule_call **call)
{
    const char *name = NULL;

    k_mutex_lock(&lock, K_FOREVER);
    /* A rule may call the same function twice */
    for (; name == NULL && *i < RUNTIME_MAX_RULES * RULE_MAX_CALLS; (*i)++) {
        const struct active_rule *r = &rules[*i / RULE_MAX_CALLS];
        size_t k = *i % RULE_MAX_CALLS;

        if (r->used && k < r->num_functions && strcmp(functions[r->function[k]].call.name, function) == 0) {
            name = r->name;
            *call = &functions[r->function[k]].call;
        }
    }
    k_mutex_unlock(&lock);
    return name;
}

static void update_rule(struct active_rule *r, const struct fasm *as)
{
    r->gpio_used = r->rule.gpio_used;
    for (size_t i = 0; i < r->num_functions; i++) {
        size_t index = r->function[i];

        if (strcmp(functions[index].call.name, as->name) == 0) {
            struct rule_call call = functions[index].call;

            install(index, as);
            functions[index].call = call;
        }
        r->gpio_used |= functions[index].gpio_used;
    }
    r->runs = 0;
    r->fails = 0;
    r->fails_in_a_row = 0;
    if (r->disabled) {
        r->disabled = false;
        rule_state_init(&r->rule, &r->state, k_uptime_get_32());
    }
}

void runtime_update_function(const struct fasm *as)
{
    for (size_t i = 0; i < ARRAY_SIZE(rules); i++) {
        struct active_rule *r = &rules[i];
        uint32_t before;

        k_mutex_lock(&lock, K_FOREVER);
        if (find_function(r, as->name) != NULL) {
            k_mutex_unlock(&lock);
            stop_thread(r);
            k_mutex_lock(&lock, K_FOREVER);
            if (r->used) { /* it may have ended just now */
                before = r->gpio_used;
                update_rule(r, as);
                board_pins_off(before & ~r->gpio_used); /* nobody would switch them off any more */
                start_thread(r);
            }
        }
        k_mutex_unlock(&lock);
    }
}

enum runtime_err runtime_stop_rule(const char *name)
{
    struct active_rule *r;

    k_mutex_lock(&lock, K_FOREVER);
    r = find(name);
    k_mutex_unlock(&lock);
    if (r != NULL) {
        stop_thread(r);
        k_mutex_lock(&lock, K_FOREVER);
        if (r->used) { /* it may have ended just now */
            end(r);
        }
        k_mutex_unlock(&lock);
    }
    return r != NULL ? RUNTIME_OK : RUNTIME_E_NOT_FOUND;
}

/* --- Inputs --- */

enum { INPUT_TIME_MS, INPUT_CLOCK, INPUT_DEVICES };

int runtime_find_input(const char *name)
{
    int value = devices_find_value(name);

    if (value >= 0) {
        return INPUT_DEVICES + value;
    }
    if (strcmp(name, "time_ms") == 0) {
        return INPUT_TIME_MS;
    }
    if (strcmp(name, "clock") == 0) {
        return INPUT_CLOCK;
    }
    return -1;
}

bool runtime_input_value(int input, int64_t *milli)
{
    struct clock_time now;

    if (input >= INPUT_DEVICES) {
        return devices_read(input - INPUT_DEVICES, milli) == 0;
    }
    if (input == INPUT_CLOCK) {
        *milli = clock_get(&now) ? (int64_t)now.minute * MILLI : -1;
        return *milli >= 0;
    }
    *milli = k_uptime_get() * MILLI;
    return true;
}

void runtime_input_names(char *buf, size_t cap)
{
    size_t n = (size_t)snprintf(buf, cap, " clock");

    for (int i = devices_next_value(-1); i >= 0 && n < cap; i = devices_next_value(i)) {
        char name[DEVICES_MAX_VALUE_NAME + 1];

        devices_value_name(i, name, sizeof(name));
        n += (size_t)snprintf(buf + n, cap - n, " %s", name);
    }
}

/* --- Status --- */

const char *runtime_running(void)
{
    const struct active_rule *r = current();

    return r != NULL ? r->name : "call";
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
        info->gpio_used = r->gpio_used;
        info->runs = r->runs;
        info->fails = r->fails;
        info->last_fail = r->last_fail;
        for (size_t k = 0; k < r->num_functions; k++) {
            const struct function *p = &functions[r->function[k]];

            if (k == 0) {
                memcpy(info->s, p->ctx.s, sizeof(info->s));
                info->result = p->result;
            }
            if (p->call.is_value) {
                memcpy(info->value[k].name, p->call.name, sizeof(info->value[k].name));
                info->value[k].valid = p->valid;
                info->value[k].value = p->value;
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

/* On the work queue: if something of a higher priority hangs, such as a function, this does not run */
static void feed(struct k_work *work)
{
    board_watchdog_feed();
    k_work_schedule(k_work_delayable_from_work(work), K_MSEC(100));
}
static K_WORK_DELAYABLE_DEFINE(feed_work, feed);

int runtime_init(void)
{
    int ret = board_watchdog_start();

    if (ret == 0) {
        k_work_schedule(&feed_work, K_NO_WAIT);
    }
    return ret;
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
    stop_thread(&rules[0]);
    k_mutex_lock(&lock, K_FOREVER);
    install(0, &as);
    memset(&rules[0], 0, sizeof(rules[0]));
    strncpy(rules[0].name, name, sizeof(rules[0].name) - 1);
    rules[0].rule = rule;
    rules[0].num_functions = 1;
    rule_state_init(&rules[0].rule, &rules[0].state, k_uptime_get_32());
    rules[0].used = true;
    start_thread(&rules[0]);
    k_mutex_unlock(&lock);
}

#endif
