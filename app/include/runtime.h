/* Runs the rules, each in a thread of its own, and the functions that they or the user call. All
 * functions run from RAM.
 */
#ifndef RUNTIME_H
#define RUNTIME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "names.h"
#include "fasm.h"
#include "rule.h"

#define RUNTIME_MAX_RULES    12
#define RUNTIME_MAX_FUNCTIONS 8 /* in all rules together */
/* Two more, so that a rule can be replaced by a new version, and the last one is for runtime_call_function() */
#define RUNTIME_ENTRIES      (RUNTIME_MAX_FUNCTIONS + RULE_MAX_CALLS + 1)
#define RUNTIME_TIMEOUT      256 /* instead of the N of fail: it ran longer than about 100 ms */
#define RUNTIME_MAX_FAILS    3 /* consecutive failures before a rule is stopped */
#define RUNTIME_ROUND_MS     10
#define RUNTIME_VALUE_MS     1000 /* conditions run their functions as often as this, like sensors */

enum runtime_err {
    RUNTIME_OK = 0,
    RUNTIME_E_ASM, /* details in struct fasm */
    RUNTIME_E_FULL,
    RUNTIME_E_NOT_FOUND,
};

struct runtime_info {
    char name[FASM_MAX_NAME + 1];
    uint32_t period_ms;
    bool once; /* ends by itself */
    bool disabled; /* after too many failures */
    bool waiting; /* because something that it reads has no value */
    uint32_t gpio_used;
    /* Of its functions */
    uint32_t runs;
    uint32_t fails;
    int32_t last_fail; /* N of the last "fail N", RUNTIME_TIMEOUT, or 0 if none */
    /* Of the first one */
    int32_t s[FN_NUM_STATE];
    int32_t result; /* what was in a0 at ret */
    /* Those that its conditions use */
    struct {
        char name[FASM_MAX_NAME + 1]; /* empty: none */
        bool valid;
        int32_t value;
    } value[RULE_MAX_CALLS];
};

/* Starts the watchdog */
int runtime_init(void);

/* --- Functions. as is the working memory of the assembler. --- */

/* Only checks and assembles it */
enum runtime_err runtime_check_function(const char *src, size_t len, struct fasm *as);

/* Runs it once, right now, with args. Afterwards, result has ctx.s, result and last_fail.
 */
enum runtime_err runtime_call_function(const char *src, size_t len, const int32_t args[FASM_MAX_ARGS], struct fasm *as,
    struct runtime_info *result);

/* --- Rules --- */

struct runtime_source {
    const char *s;
    size_t len;
    const struct rule_call *call; /* its arguments */
};

/* Replaces the rule with the same name. calls: those of struct rule_calls. Their state is kept
 * from call to call. If one is wrong, failed is its index, and nothing was changed.
 */
enum runtime_err runtime_start_rule(const char *name, const struct rule *rule, const struct runtime_source *calls,
    size_t num_calls, struct fasm *as, size_t *failed);

/* The rules that use a loaded function: starts with *i = 0, returns the next one with its call, or NULL */
const char *runtime_next_rule_using(const char *function, size_t *i, const struct rule_call **call);
/* They run the new version in as from now on, and otherwise go on as before. One that was stopped after failures starts
 * again.
 */
void runtime_update_function(const struct fasm *as);

/* Ends a rule and switches its pins off */
enum runtime_err runtime_stop_rule(const char *name);

/* i < RUNTIME_MAX_RULES. False if it is not used. */
bool runtime_get_rule(size_t i, struct runtime_info *info);
bool runtime_find_rule(const char *name, struct runtime_info *info);

/* --- What conditions can read: time_ms, clock (minutes of the day), and the
 * values of devices.h ---
 */

/* Returns -1 if there is none with this name. The number is valid while a rule uses it. */
int runtime_find_input(const char *name);
/* To a whole number, as arguments of functions are */
int32_t runtime_round(int64_t milli);
/* All names, each with a space in front */
void runtime_input_names(char *buf, size_t cap);

/* --- For rules, only while they run --- */

/* In thousandths. False if it has no value now. */
bool runtime_input_value(int input, int64_t *milli);
/* index in struct rule_calls. False if it failed, or if an argument has no value now. */
bool runtime_run_function(size_t index);
/* The same for a condition: its result in thousandths, at most RUNTIME_VALUE_MS old. As with a sensor, it may fail
 * twice in a row, then it has no value.
 */
bool runtime_function_value(size_t index, int64_t *milli);

/* For the built-in functions: name of the rule that calls them */
const char *runtime_running(void);
/* When the function that runs in this thread began, in cycles */
uint32_t *runtime_began(void);

#ifdef CONFIG_APP_SELFTEST
size_t runtime_functions_used(void);
/* Runs unchecked machine code, to test the crash handling */
void runtime_inject(const char *name, const uint32_t *code, size_t num_words);
#endif

#endif
