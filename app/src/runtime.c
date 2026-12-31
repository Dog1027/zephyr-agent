#include "runtime.h"

#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "board.h"
#include "clock.h"
#include "devices.h"
#include "events.h"
#include "functions.h"

#define RULE_STACK_SIZE 1536 /* with the called firmware functions; at most 750 measured on the ESP32-C6 */
#define RULE_PRIORITY   K_PRIO_PREEMPT(1)
/* Each has a thread of its own, so a slow one only delays itself */
struct active_rule {
    bool used;
    bool started; /* there is a thread, which may have ended by itself */
    struct k_thread thread;
    struct k_sem stop; /* given to end the thread */
    uint32_t began; /* see runtime_began() */
    bool disabled;
    bool waiting;
    char name[APP_MAX_NAME + 1];
    struct rule_calls calls;
    struct function {
        uint8_t slot; /* see functions.h */
        /* For conditions */
        int32_t value; /* the last result without a failure */
        bool valid;
        uint8_t misses; /* failures in a row */
        int64_t read_at; /* 0: never */
    } function[RULE_MAX_CALLS]; /* in the order of calls */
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

int32_t runtime_round(int64_t milli)
{
    return (int32_t)((milli + (milli < 0 ? -MILLI / 2 : MILLI / 2)) / MILLI);
}

/* Reads the arguments. False if one has no value now. */
static bool get_args(const struct rule_call *call, int32_t args[RULE_MAX_ARGS])
{
    memset(args, 0, RULE_MAX_ARGS * sizeof(args[0]));
    for (size_t i = 0; i < call->num_args; i++) {
        const struct rule_arg *arg = &call->arg[i];
        int64_t milli = 0;

        if (arg->is_input && !runtime_input_value(arg->value, &milli)) {
            return false;
        }
        args[i] = arg->is_input ? runtime_round(milli) : arg->value;
    }
    return true;
}

/* For the rule of this thread */
static bool run(struct active_rule *r, size_t index, const int32_t args[RULE_MAX_ARGS], int32_t *result)
{
    int32_t ret = functions_run(r->function[index].slot, args, result);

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
    int32_t args[RULE_MAX_ARGS], result;

    if (!get_args(&r->calls.call[index], args)) {
        return false;
    }
    if (!run(r, index, args, &result)) {
        r->fails_in_a_row++;
        return false;
    }
    r->fails_in_a_row = 0;
    return true;
}

bool runtime_function_value(size_t index, int64_t *milli)
{
    static const int32_t no_args[RULE_MAX_ARGS];
    struct active_rule *r = current();
    struct function *p = &r->function[index];
    int64_t now = k_uptime_get();
    int32_t result;

    if (p->read_at == 0 || now - p->read_at >= RUNTIME_VALUE_MS) {
        p->read_at = now;
        if (run(r, index, no_args, &result)) {
            p->misses = 0;
            p->value = result;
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
    for (size_t i = 0; i < r->calls.num; i++) {
        functions_free(r->function[i].slot);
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
    int32_t args[RULE_MAX_ARGS];
    bool missing = (r->rule.needs_clock && !clock_get(&now))
        || !rule_read(&r->rule, &r->state);

    for (size_t i = 0; !missing && i < r->calls.num; i++) {
        missing = !get_args(&r->calls.call[i], args);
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

/* With the pins of its functions */
static void set_gpio_used(struct active_rule *r)
{
    r->gpio_used = r->rule.gpio_used;
    for (size_t i = 0; i < r->calls.num; i++) {
        r->gpio_used |= functions_gpio_used(r->function[i].slot);
    }
}

enum runtime_err runtime_start_rule(const char *name, const struct rule *rule, const struct rule_calls *calls,
    const uint8_t slots[RULE_MAX_CALLS])
{
    struct active_rule *r;

    k_mutex_lock(&lock, K_FOREVER);
    r = find(name);
    for (size_t i = 0; r == NULL && i < ARRAY_SIZE(rules); i++) {
        if (!rules[i].used) {
            r = &rules[i];
        }
    }
    if (r == NULL || functions_in_use() - (r->used ? r->calls.num : 0) > FUNCTIONS_MAX) {
        for (size_t i = 0; i < calls->num; i++) {
            functions_free(slots[i]);
        }
        k_mutex_unlock(&lock);
        return RUNTIME_E_FULL;
    }
    k_mutex_unlock(&lock);

    stop_thread(r);
    k_mutex_lock(&lock, K_FOREVER);
    if (r->used) {
        end(r);
    }
    memset(r, 0, sizeof(*r));
    strncpy(r->name, name, sizeof(r->name) - 1);
    r->rule = *rule;
    r->calls = *calls;
    for (size_t i = 0; i < calls->num; i++) {
        r->function[i].slot = slots[i];
    }
    set_gpio_used(r);
    rule_state_init(&r->rule, &r->state, k_uptime_get_32());
    r->used = true;
    start_thread(r);
    k_mutex_unlock(&lock);
    return RUNTIME_OK;
}

const char *runtime_next_rule_using(const char *function, size_t *i, const struct rule_call **call)
{
    const char *name = NULL;

    k_mutex_lock(&lock, K_FOREVER);
    /* A rule may call the same function twice */
    for (; name == NULL && *i < RUNTIME_MAX_RULES * RULE_MAX_CALLS; (*i)++) {
        const struct active_rule *r = &rules[*i / RULE_MAX_CALLS];
        size_t k = *i % RULE_MAX_CALLS;

        if (r->used && k < r->calls.num && strcmp(r->calls.call[k].name, function) == 0) {
            name = r->name;
            *call = &r->calls.call[k];
        }
    }
    k_mutex_unlock(&lock);
    return name;
}

static void update_rule(struct active_rule *r, const char *function, void (*replace)(uint8_t slot))
{
    for (size_t i = 0; i < r->calls.num; i++) {
        if (strcmp(r->calls.call[i].name, function) == 0) {
            replace(r->function[i].slot);
            r->function[i] = (struct function){ .slot = r->function[i].slot };
        }
    }
    set_gpio_used(r);
    r->runs = 0;
    r->fails = 0;
    r->fails_in_a_row = 0;
    if (r->disabled) {
        r->disabled = false;
        rule_state_init(&r->rule, &r->state, k_uptime_get_32());
    }
}

void runtime_update_function(const char *function, void (*replace)(uint8_t slot))
{
    const struct rule_call *call;
    size_t i = 0;

    while (runtime_next_rule_using(function, &i, &call) != NULL) {
        struct active_rule *r = &rules[(i - 1) / RULE_MAX_CALLS];

        i = ROUND_UP(i, RULE_MAX_CALLS); /* all calls of a rule at once */
        stop_thread(r);
        k_mutex_lock(&lock, K_FOREVER);
        if (r->used) { /* it may have ended just now */
            uint32_t before = r->gpio_used;

            update_rule(r, function, replace);
            board_pins_off(before & ~r->gpio_used); /* nobody would switch them off any more */
            start_thread(r);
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
        info->period_ms = r->rule.period_ms;
        info->once = r->rule.once || (r->rule.kind == RULE_AFTER && r->rule.period_ms > 0);
        info->disabled = r->disabled;
        info->waiting = r->waiting && !r->disabled;
        info->gpio_used = r->gpio_used;
        info->runs = r->runs;
        info->fails = r->fails;
        info->last_fail = r->last_fail;
        for (size_t k = 0; k < r->calls.num; k++) {
            const struct function *p = &r->function[k];

            info->slot[k] = p->slot;
            if (r->calls.call[k].is_value) {
                memcpy(info->value[k].name, r->calls.call[k].name, sizeof(info->value[k].name));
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
