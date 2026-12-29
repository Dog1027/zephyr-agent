#include "inputs.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>

#define PERIOD K_SECONDS(1)

#define INPUT(_name, _unit, _description, _read) { #_name, _unit, _description, _read },
const struct input inputs[NUM_INPUTS] = { INPUTS(INPUT) };

/* Written on the work queue, read by the function loop, which must not wait */
static atomic_t values[NUM_INPUTS];
static atomic_t valid[NUM_INPUTS];

static void read_all(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(read_work, read_all);

static void read_all(struct k_work *work)
{
    ARG_UNUSED(work);

    for (size_t i = 0; i < NUM_INPUTS; i++) {
        int32_t value;
        bool ok = inputs[i].read(&value) == 0;

        if (ok) {
            atomic_set(&values[i], value);
        }
        atomic_set(&valid[i], ok);
    }
    k_work_schedule(&read_work, PERIOD);
}

void inputs_start(void)
{
    k_work_schedule(&read_work, K_NO_WAIT);
}

bool inputs_get(size_t i, int32_t *value)
{
    *value = (int32_t)atomic_get(&values[i]);
    return atomic_get(&valid[i]) != 0;
}
