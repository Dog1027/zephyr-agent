#include "functions.h"

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "board.h"
#include "builtins.h"
#include "crash.h"
#include "function_exec.h"
#include "function_list.h"
#include "isa.h"

#define RUN_PRIORITY K_PRIO_COOP(0) /* while a function runs, for exact times. Interrupts still come. */

BUILD_ASSERT(FUNCTIONS_TIMEOUT == ISA_TIMEOUT);
BUILD_ASSERT(RULE_MAX_ARGS == FASM_MAX_ARGS);
BUILD_ASSERT(FUNCTIONS_SLOTS <= CRASH_MAX_ENTRIES);

/* volatile: every store must reach RAM before the code is executed */
static volatile uint32_t code[FUNCTIONS_SLOTS][FASM_MAX_WORDS] __aligned(16);

static struct slot {
    bool used;
    uint32_t gpio_used;
    struct fn_ctx ctx;
    int32_t status;
    int32_t result;
} slots[FUNCTIONS_SLOTS];
#define ONCE (FUNCTIONS_SLOTS - 1) /* for function_run_once() */

/* --- The loaded ones --- */

void functions_load(void)
{
    function_list_load();
}

const char *functions_name(size_t i)
{
    return function_list_name(i);
}

bool functions_exists(const char *name)
{
    return function_list_state(name) != FUNCTION_NONE;
}

int functions_save(const char *name)
{
    return function_list_state(name) == FUNCTION_SAVED ? 0 : function_list_save(name);
}

/* --- Slots --- */

int32_t functions_run(uint8_t slot, const int32_t args[RULE_MAX_ARGS], int32_t *result)
{
    struct slot *p = &slots[slot];
    int priority = k_thread_priority_get(k_current_get());

    p->ctx.time_ms = (int32_t)k_uptime_get();
    for (size_t i = 0; i < NUM_PINS; i++) {
        p->ctx.pin[i] = board_pin_is_on(pins[i].gpio);
    }

    crash_enter(slot);
    k_thread_priority_set(k_current_get(), RUN_PRIORITY);
    builtins_begin();
    p->status = isa_call(PORT_EXEC_ADDR(code[slot]), &p->ctx, args, &p->result);
    k_thread_priority_set(k_current_get(), priority);
    crash_leave(slot);
    *result = p->result;
    return p->status;
}

uint32_t functions_gpio_used(uint8_t slot)
{
    return slots[slot].gpio_used;
}

void functions_free(uint8_t slot)
{
    slots[slot].used = false;
}

size_t functions_in_use(void)
{
    size_t n = 0;

    for (size_t i = 0; i < ARRAY_SIZE(slots); i++) {
        n += slots[i].used;
    }
    return n;
}

void function_replace(uint8_t slot, const struct fasm *as)
{
    struct slot *p = &slots[slot];

    for (size_t i = 0; i < as->num_words; i++) {
        code[slot][i] = as->code[i];
    }
    isa_sync_code();
    memset(p, 0, sizeof(*p));
    p->used = true;
    p->gpio_used = as->gpio_used;
    crash_set_name(slot, as->name);
}

int function_install(const struct fasm *as)
{
    for (uint8_t i = 0; i < ONCE; i++) {
        if (!slots[i].used) {
            function_replace(i, as);
            return i;
        }
    }
    return -1;
}

void function_run_once(const struct fasm *as, const int32_t args[FASM_MAX_ARGS], struct function_outcome *state)
{
    int32_t result;

    function_replace(ONCE, as);
    functions_run(ONCE, args, &result);
    function_get_outcome(ONCE, state);
    functions_free(ONCE);
}

void function_get_outcome(uint8_t slot, struct function_outcome *state)
{
    const struct slot *p = &slots[slot];

    state->status = p->status;
    state->result = p->result;
    memcpy(state->s, p->ctx.s, sizeof(state->s));
}
