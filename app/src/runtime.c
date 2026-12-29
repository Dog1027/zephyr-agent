#include "runtime.h"

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include "board.h"
#include "crash.h"
#include "isa.h"

LOG_MODULE_REGISTER(runtime, LOG_LEVEL_INF);

#define NUM_SLOTS       (RUNTIME_MAX_FUNCS + 1) /* one spare for replacing */
#define LOOP_STACK_SIZE 2048
#define LOOP_PRIORITY   K_PRIO_PREEMPT(1)

typedef int32_t (*fn_t)(struct fn_ctx *ctx);

struct entry {
    bool used;
    bool disabled;
    uint8_t slot;
    uint8_t fails_in_a_row;
    char name[FASM_MAX_NAME + 1];
    uint32_t period_ms;
    uint32_t gpio_used;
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

/* --- Loop thread --- */

static void disable(struct entry *e)
{
    board_gpio_safe(e->gpio_used);
    e->gpio_used = 0; /* other functions may use the pins now */
    e->disabled = true;
    /* Not printk: that would make the loop wait for the serial port */
    LOG_WRN("%s disabled after %d failures, last code %d", e->name, RUNTIME_MAX_FAILS,
        e->last_fail);
}

static void call(struct entry *e, int64_t now)
{
    fn_t fn = (fn_t)BOARD_EXEC_ADDR(slots[e->slot]);
    int32_t ret;

    e->ctx.time_ms = (int32_t)now;
    for (size_t i = 0; i < NUM_INPUTS; i++) {
        inputs_get(i, &e->ctx.in[i]);
    }

    crash_enter(e - table);
    ret = fn(&e->ctx);
    crash_leave();
    board_after_call();

    e->runs++;
    if (ret == 0) {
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

        if (!e->used || e->disabled || now < e->next_due) {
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
static struct entry *install(struct entry *replaced, const char *name, uint32_t period_ms,
    uint32_t gpio_used, const uint32_t *code, size_t num_words)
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
    for (size_t i = 0; i < num_words; i++) {
        slots[slot][i] = code[i];
    }
    isa_sync_code();
    slot_used[slot] = true;

    if (replaced != NULL) {
        slot_used[replaced->slot] = false;
        board_gpio_safe(replaced->gpio_used & ~gpio_used);
    }

    memset(e, 0, sizeof(*e));
    strncpy(e->name, name, sizeof(e->name) - 1);
    e->slot = (uint8_t)slot;
    e->period_ms = period_ms;
    e->gpio_used = gpio_used;
    e->next_due = k_uptime_get();
    crash_set_name(e - table, e->name);
    e->used = true;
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
    memcpy(info->s, e->ctx.s, sizeof(info->s));
}

/* With result, the function is called once and removed again before the loop can see it */
static enum runtime_err load(const char *src, size_t len, struct fasm *as, struct runtime_info *result)
{
    struct fasm_env env = names_env;
    enum runtime_err err = RUNTIME_E_ASM;

    k_mutex_lock(&load_lock, K_FOREVER);

    /* The name, and with it the function being replaced, is only known after
     * assembling. Pin conflicts are rare: check them afterwards and assemble
     * again to get the error with its line number.
     */
    if (fasm_assemble(as, &env, src, len) == FASM_OK) {
        struct entry *old;

        k_mutex_lock(&table_lock, K_FOREVER);
        old = replaced_by(as);
        env.gpio_busy = gpio_busy(old);
        if ((as->gpio_used & env.gpio_busy) == 0) {
            struct entry *e =
                install(old, as->name, as->period_ms, as->gpio_used, as->code, as->num_words);

            err = e != NULL ? RUNTIME_OK : RUNTIME_E_FULL;
            if (e != NULL && result != NULL) {
                call(e, k_uptime_get());
                copy_info(e, result);
                slot_used[e->slot] = false;
                e->used = false;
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

    if (fasm_assemble(as, &env, src, len) != FASM_OK) {
        return RUNTIME_E_ASM;
    }

    k_mutex_lock(&table_lock, K_FOREVER);
    old = replaced_by(as);
    env.gpio_busy = gpio_busy(old);
    for (size_t i = 0; i < ARRAY_SIZE(table); i++) {
        used += table[i].used;
    }
    k_mutex_unlock(&table_lock);

    if ((as->gpio_used & env.gpio_busy) != 0) {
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
        board_gpio_safe(e->gpio_used);
        slot_used[e->slot] = false;
        e->used = false;
        err = RUNTIME_OK;
    }
    k_mutex_unlock(&table_lock);
    k_mutex_unlock(&load_lock);
    return err;
}

bool runtime_set_pin(uint8_t gpio, bool high, char owner[FASM_MAX_NAME + 1])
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
        board_gpio_write(gpio, high);
    }
    k_mutex_unlock(&table_lock);
    return ok;
}

/* --- Status --- */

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
    k_mutex_lock(&table_lock, K_FOREVER);
    install(NULL, name, FASM_PERIOD_STEP, 0, code, num_words);
    k_mutex_unlock(&table_lock);
}

#endif
