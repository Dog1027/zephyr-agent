#include "inputs.h"

#include <stdio.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#define ROUND     K_MSEC(100)
#define MAX_FAILS 3 /* in a row; a single one may be a disturbance */

#define INPUT(_name, _unit, _description, _period_ms, _read) { #_name, _unit, _description, _period_ms, _read },
const struct input inputs[NUM_INPUTS] = { INPUTS(INPUT) };

BUILD_ASSERT(NUM_INPUTS <= 32);

/* Written here, read by the rules, which must not wait. Bits are indexes in inputs[]. */
static atomic_t values[NUM_INPUTS];
static atomic_t valid;
static atomic_t used; /* by active rules */

/* Only one at a time: the work queue for rules, or a command */
static K_MUTEX_DEFINE(reading);
static int64_t next[NUM_INPUTS];
static uint8_t fails[NUM_INPUTS];

static void read_used(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(read_work, read_used);

static bool read_one(size_t i)
{
    int32_t value;

    next[i] = k_uptime_get() + inputs[i].period_ms;
    if (inputs[i].read(&value) == 0) {
        atomic_set(&values[i], value);
        atomic_or(&valid, (atomic_val_t)BIT(i));
        fails[i] = 0;
        return true;
    }
    if (fails[i] < MAX_FAILS && ++fails[i] == MAX_FAILS) {
        atomic_and(&valid, ~(atomic_val_t)BIT(i));
    }
    return false;
}

static void read_used(struct k_work *work)
{
    ARG_UNUSED(work);

    k_mutex_lock(&reading, K_FOREVER);
    for (size_t i = 0; i < NUM_INPUTS; i++) {
        if ((atomic_get(&used) & BIT(i)) != 0 && k_uptime_get() >= next[i]) {
            read_one(i);
        }
    }
    k_mutex_unlock(&reading);
    if (atomic_get(&used) != 0) {
        k_work_schedule(&read_work, ROUND);
    }
}

void inputs_use(uint32_t mask)
{
    atomic_set(&used, (atomic_val_t)mask);
    if (mask != 0) {
        k_work_schedule(&read_work, K_NO_WAIT);
    }
}

bool inputs_read(uint32_t mask)
{
    bool ok = true;

    k_mutex_lock(&reading, K_FOREVER);
    for (size_t i = 0; i < NUM_INPUTS; i++) {
        /* What rules use is new enough */
        if ((mask & BIT(i)) == 0 || (atomic_get(&used) & atomic_get(&valid) & BIT(i)) != 0) {
            continue;
        }
        fails[i] = 0;
        while (!read_one(i) && fails[i] < MAX_FAILS) {
        }
        ok = ok && fails[i] == 0;
    }
    k_mutex_unlock(&reading);
    return ok;
}

bool inputs_get(size_t i, int32_t *value)
{
    *value = (int32_t)atomic_get(&values[i]);
    return (atomic_get(&valid) & BIT(i)) != 0;
}

void inputs_describe(uint32_t mask, char *buf, size_t cap)
{
    size_t n = 0;

    buf[0] = '\0';
    for (size_t i = 0; i < NUM_INPUTS; i++) {
        uint32_t ms = inputs[i].period_ms;

        if ((mask & BIT(i)) != 0 && n < cap) {
            n += (size_t)snprintf(buf + n, cap - n, "%s%s every %u %s", n > 0 ? ", " : "", inputs[i].name,
                (unsigned int)(ms % 1000 == 0 ? ms / 1000 : ms), ms % 1000 == 0 ? "s" : "ms");
        }
    }
}
