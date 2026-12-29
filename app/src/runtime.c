#include "runtime.h"

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "board.h"
#include "crash.h"
#include "events.h"
#include "isa.h"

#define NUM_SLOTS       (RUNTIME_MAX_FUNCS + 1) /* one spare for replacing */
#define LOOP_STACK_SIZE 3072 /* the called firmware functions use it as well */
#define LOOP_PRIORITY   K_PRIO_PREEMPT(1)

struct entry {
    bool used;
    bool disabled;
    uint8_t slot;
    uint8_t fails_in_a_row;
    char name[FASM_MAX_NAME + 1];
    uint32_t period_ms;
    uint32_t gpio_used;
    uint32_t vars_in;
    uint32_t vars_out;
    bool waiting;
    uint32_t runs;
    uint32_t fails;
    int32_t last_fail;
    int64_t next_due;
    struct fn_ctx ctx;
};

/* volatile: every store must reach RAM before the code is executed */
static volatile uint32_t slots[NUM_SLOTS][FASM_MAX_WORDS] __aligned(16);
static bool slot_used[NUM_SLOTS];
static struct entry table[RUNTIME_MAX_FUNCS];
static const struct entry *running;

/* Shared values. A name stays as long as a function uses it, even without one that writes it. */
static fasm_vars var_names;
static int32_t var_values[FASM_MAX_VARS];
static uint32_t vars_valid;

/* In ctx before the first value. Not in the documentation, as nobody measures it. */
#define NO_VALUE INT32_MIN

/* Held by the loop during a whole round, so changes to the table and the slots
 * only happen between two rounds. Never held while assembling.
 */
static K_MUTEX_DEFINE(table_lock);
/* One load or remove at a time */
static K_MUTEX_DEFINE(load_lock);

static K_THREAD_STACK_DEFINE(loop_stack, LOOP_STACK_SIZE);
static struct k_thread loop_thread;

static struct entry *find(const char *name)
{
    for (size_t i = 0; i < ARRAY_SIZE(table); i++) {
        if (table[i].used && strcmp(table[i].name, name) == 0) {
            return &table[i];
        }
    }
    return NULL;
}

/* GPIOs of all functions except the given one */
static uint32_t gpio_busy(const struct entry *except)
{
    uint32_t mask = 0;

    for (size_t i = 0; i < ARRAY_SIZE(table); i++) {
        if (table[i].used && &table[i] != except) {
            mask |= table[i].gpio_used;
        }
    }
    return mask;
}

/* Shared values written by all functions except the given one */
static uint32_t vars_busy(const struct entry *except)
{
    uint32_t mask = 0;

    for (size_t i = 0; i < ARRAY_SIZE(table); i++) {
        if (table[i].used && &table[i] != except) {
            mask |= table[i].vars_out;
        }
    }
    return mask;
}

static void free_unused_vars(void)
{
    uint32_t used = 0;

    for (size_t i = 0; i < ARRAY_SIZE(table); i++) {
        if (table[i].used) {
            used |= table[i].vars_in | table[i].vars_out;
        }
    }
    for (size_t i = 0; i < FASM_MAX_VARS; i++) {
        if ((used & BIT(i)) == 0) {
            var_names[i][0] = '\0';
        }
    }
}

/* --- Loop thread --- */

static void disable(struct entry *e)
{
    board_pins_off(e->gpio_used);
    e->gpio_used = 0; /* other functions may use the pins now */
    vars_valid &= ~e->vars_out;
    e->vars_out = 0;
    e->disabled = true;
    events_add(EVENT_STOPPED, e->name, e->last_fail);
}

static void copy_vars(struct entry *e, bool before)
{
    for (size_t i = 0; i < FASM_MAX_VARS; i++) {
        if (before && ((e->vars_in | e->vars_out) & BIT(i)) != 0) {
            e->ctx.var[i] = (vars_valid & BIT(i)) != 0 ? var_values[i] : NO_VALUE;
        }
        else if (!before && (e->vars_out & BIT(i)) != 0 && e->ctx.var[i] != NO_VALUE) {
            var_values[i] = e->ctx.var[i];
            vars_valid |= BIT(i);
        }
    }
}

/* Whether everything that it reads has a value. If not, its pins must not stay on because of an
 * old one.
 */
static bool has_values(struct entry *e)
{
    bool missing = (e->vars_in & ~vars_valid) != 0;

    if (missing && !e->waiting) {
        board_pins_off(e->gpio_used);
    }
    e->waiting = missing;
    return !missing;
}

static void call(struct entry *e, int64_t now)
{
    int32_t ret;

    e->ctx.time_ms = (int32_t)now;
    for (size_t i = 0; i < NUM_INPUTS; i++) {
        inputs_get(i, &e->ctx.in[i]);
    }
    copy_vars(e, true);

    crash_enter(e - table);
    running = e;
    ret = isa_call(PORT_EXEC_ADDR(slots[e->slot]), &e->ctx);
    running = NULL;
    crash_leave();

    e->runs++;
    if (ret == 0) {
        copy_vars(e, false);
        e->fails_in_a_row = 0;
        return;
    }
    e->fails++;
    e->last_fail = ret;
    if (++e->fails_in_a_row >= RUNTIME_MAX_FAILS) {
        disable(e);
    }
}

static void run_round(int64_t now)
{
    for (size_t i = 0; i < ARRAY_SIZE(table); i++) {
        struct entry *e = &table[i];

        if (!e->used || e->disabled || now < e->next_due || !has_values(e)) {
            continue;
        }
        call(e, now);
        e->next_due += e->period_ms;
        if (e->next_due <= now) { /* late by a whole period: skip, do not catch up */
            e->next_due = now + e->period_ms;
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
        int64_t now;

        k_mutex_lock(&table_lock, K_FOREVER);
        now = k_uptime_get();
        run_round(now);
        k_mutex_unlock(&table_lock);
        board_watchdog_feed();

        next += FASM_PERIOD_STEP;
        if (next <= now) {
            next = now + FASM_PERIOD_STEP;
        }
        k_sleep(K_TIMEOUT_ABS_MS(next));
    }
}

/* --- Loading --- */

/* A function that runs once never replaces another */
static struct entry *replaced_by(const struct fasm *as)
{
    return as->period_ms != 0 ? find(as->name) : NULL;
}

/* With table_lock held. replaced is NULL for a new function. Returns NULL if the table is
 * full.
 */
static struct entry *install(struct entry *replaced, const struct fasm *as)
{
    struct entry *e = replaced;
    size_t slot = 0;

    for (size_t i = 0; e == NULL && i < ARRAY_SIZE(table); i++) {
        if (!table[i].used) {
            e = &table[i];
        }
    }
    if (e == NULL) {
        return NULL;
    }

    /* There are more slots than table entries, so one is always free. */
    while (slot_used[slot]) {
        slot++;
    }
    for (size_t i = 0; i < as->num_words; i++) {
        slots[slot][i] = as->code[i];
    }
    isa_sync_code();
    slot_used[slot] = true;

    if (replaced != NULL) {
        slot_used[replaced->slot] = false;
        events_forget(as->name);
        board_pins_off(replaced->gpio_used & ~as->gpio_used);
        vars_valid &= ~replaced->vars_out;
    }

    memset(e, 0, sizeof(*e));
    strncpy(e->name, as->name, sizeof(e->name) - 1);
    e->slot = (uint8_t)slot;
    e->period_ms = as->period_ms;
    e->gpio_used = as->gpio_used;
    e->vars_in = as->vars_in;
    e->vars_out = as->vars_out;
    memcpy(var_names, as->vars, sizeof(var_names));
    vars_valid &= ~as->vars_out;
    e->next_due = k_uptime_get();
    crash_set_name(e - table, e->name);
    e->used = true;
    free_unused_vars();
    return e;
}

static void copy_info(const struct entry *e, struct runtime_info *info)
{
    memcpy(info->name, e->name, sizeof(info->name));
    info->period_ms = e->period_ms;
    info->gpio_used = e->gpio_used;
    info->runs = e->runs;
    info->fails = e->fails;
    info->last_fail = e->last_fail;
    info->disabled = e->disabled;
    info->waiting = e->waiting && !e->disabled;
    info->vars_in = e->vars_in;
    memcpy(info->s, e->ctx.s, sizeof(info->s));
}

/* With result, the function is called once and removed again before the loop can see it */
static enum runtime_err load(const char *src, size_t len, struct fasm *as, struct runtime_info *result)
{
    struct fasm_env env = names_env;
    enum runtime_err err = RUNTIME_E_ASM;

    k_mutex_lock(&load_lock, K_FOREVER);
    env.vars = &var_names; /* only changes with load_lock held */

    /* The name, and with it the function being replaced, is only known after
     * assembling. Pin conflicts are rare: check them afterwards and assemble
     * again to get the error with its line number.
     */
    if (fasm_assemble(as, &env, src, len) == FASM_OK) {
        struct entry *old;

        k_mutex_lock(&table_lock, K_FOREVER);
        old = replaced_by(as);
        env.gpio_busy = gpio_busy(old);
        env.vars_busy = vars_busy(old);
        if (result != NULL && (as->vars_in & ~vars_valid) != 0) {
            err = RUNTIME_E_NO_VALUE;
        }
        else if ((as->gpio_used & env.gpio_busy) == 0 && (as->vars_out & env.vars_busy) == 0) {
            struct entry *e = install(old, as);

            err = e != NULL ? RUNTIME_OK : RUNTIME_E_FULL;
            if (e != NULL && result != NULL) {
                call(e, k_uptime_get());
                copy_info(e, result);
                slot_used[e->slot] = false;
                e->used = false;
                free_unused_vars();
            }
        }
        k_mutex_unlock(&table_lock);

        if (err == RUNTIME_E_ASM) {
            fasm_assemble(as, &env, src, len);
        }
    }

    k_mutex_unlock(&load_lock);
    return err;
}

enum runtime_err runtime_load(const char *src, size_t len, struct fasm *as)
{
    return load(src, len, as, NULL);
}

enum runtime_err runtime_run_once(const char *src, size_t len, struct fasm *as,
    struct runtime_info *result)
{
    return load(src, len, as, result);
}

enum runtime_err runtime_check(const char *src, size_t len, struct fasm *as)
{
    struct fasm_env env = names_env;
    const struct entry *old;
    size_t used = 0;

    env.vars = &var_names;
    if (fasm_assemble(as, &env, src, len) != FASM_OK) {
        return RUNTIME_E_ASM;
    }

    k_mutex_lock(&table_lock, K_FOREVER);
    old = replaced_by(as);
    env.gpio_busy = gpio_busy(old);
    env.vars_busy = vars_busy(old);
    for (size_t i = 0; i < ARRAY_SIZE(table); i++) {
        used += table[i].used;
    }
    k_mutex_unlock(&table_lock);

    if ((as->gpio_used & env.gpio_busy) != 0 || (as->vars_out & env.vars_busy) != 0) {
        fasm_assemble(as, &env, src, len);
        return RUNTIME_E_ASM;
    }
    return old == NULL && used == ARRAY_SIZE(table) ? RUNTIME_E_FULL : RUNTIME_OK;
}

enum runtime_err runtime_remove(const char *name)
{
    enum runtime_err err = RUNTIME_E_NOT_FOUND;
    struct entry *e;

    k_mutex_lock(&load_lock, K_FOREVER);
    k_mutex_lock(&table_lock, K_FOREVER);
    e = find(name);
    if (e != NULL) {
        events_forget(e->name);
        board_pins_off(e->gpio_used);
        slot_used[e->slot] = false;
        vars_valid &= ~e->vars_out;
        e->used = false;
        free_unused_vars();
        err = RUNTIME_OK;
    }
    k_mutex_unlock(&table_lock);
    k_mutex_unlock(&load_lock);
    return err;
}

bool runtime_set_pin(uint8_t gpio, bool on, char owner[FASM_MAX_NAME + 1])
{
    bool ok = true;

    k_mutex_lock(&table_lock, K_FOREVER);
    for (size_t i = 0; i < ARRAY_SIZE(table); i++) {
        if (table[i].used && (table[i].gpio_used & BIT(gpio)) != 0) {
            memcpy(owner, table[i].name, sizeof(table[i].name));
            ok = false;
        }
    }
    if (ok) {
        board_pin_set(gpio, on);
    }
    k_mutex_unlock(&table_lock);
    return ok;
}

/* --- Status --- */

const char *runtime_running(void)
{
    return running != NULL ? running->name : "";
}

bool runtime_get(size_t i, struct runtime_info *info)
{
    const struct entry *e = &table[i];
    bool used;

    k_mutex_lock(&table_lock, K_FOREVER);
    used = e->used;
    if (used) {
        copy_info(e, info);
    }
    k_mutex_unlock(&table_lock);
    return used;
}

bool runtime_get_var(size_t i, struct runtime_var *var)
{
    bool used;

    memset(var, 0, sizeof(*var));
    k_mutex_lock(&table_lock, K_FOREVER);
    used = var_names[i][0] != '\0';
    memcpy(var->name, var_names[i], sizeof(var->name));
    var->valid = (vars_valid & BIT(i)) != 0;
    var->value = var_values[i];
    for (size_t k = 0; k < ARRAY_SIZE(table); k++) {
        if (table[k].used && (table[k].vars_out & BIT(i)) != 0) {
            memcpy(var->writer, table[k].name, sizeof(var->writer));
        }
    }
    k_mutex_unlock(&table_lock);
    return used;
}

bool runtime_find(const char *name, struct runtime_info *info)
{
    for (size_t i = 0; i < RUNTIME_MAX_FUNCS; i++) {
        if (runtime_get(i, info) && strcmp(info->name, name) == 0) {
            return true;
        }
    }
    return false;
}

int runtime_init(void)
{
    int ret = board_watchdog_start();

    if (ret != 0) {
        return ret;
    }
    k_thread_create(&loop_thread, loop_stack, K_THREAD_STACK_SIZEOF(loop_stack), loop, NULL, NULL,
        NULL, LOOP_PRIORITY, 0, K_NO_WAIT);
    k_thread_name_set(&loop_thread, "functions");
    return 0;
}

#ifdef CONFIG_APP_SELFTEST

size_t runtime_slots_used(void)
{
    size_t n = 0;

    k_mutex_lock(&table_lock, K_FOREVER);
    for (size_t i = 0; i < ARRAY_SIZE(slot_used); i++) {
        n += slot_used[i];
    }
    k_mutex_unlock(&table_lock);
    return n;
}

void runtime_inject(const char *name, const uint32_t *code, size_t num_words)
{
    static struct fasm as;

    memset(&as, 0, sizeof(as));
    strncpy(as.name, name, sizeof(as.name) - 1);
    as.period_ms = FASM_PERIOD_STEP;
    memcpy(as.code, code, num_words * sizeof(*code));
    as.num_words = num_words;
    k_mutex_lock(&table_lock, K_FOREVER);
    memcpy(as.vars, var_names, sizeof(as.vars));
    install(NULL, &as);
    k_mutex_unlock(&table_lock);
}

#endif
