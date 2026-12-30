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

enum runtime_err {
    RUNTIME_OK = 0,
    RUNTIME_E_ASM, /* details in struct fasm */
    RUNTIME_E_FULL,
    RUNTIME_E_NOT_FOUND,
    RUNTIME_E_NO_VALUE, /* a shared value that it reads */
};

struct runtime_info {
    char name[FASM_MAX_NAME + 1];
    enum rule_kind kind;
    uint32_t period_ms;
    bool once; /* ends by itself */
    bool disabled; /* after too many failures */
    bool waiting; /* because something that it reads has no value */
    uint32_t vars_in; /* shared values that it reads, bits are indexes */
    uint32_t gpio_used;
    /* Of its functions */
    uint32_t runs;
    uint32_t fails;
    int32_t last_fail; /* N of the last "fail N", RUNTIME_TIMEOUT, or 0 if none */
    /* Of the first one */
    int32_t s[FN_NUM_STATE];
    int32_t var[FASM_MAX_VARS];
};

/* Starts the watchdog */
int runtime_init(void);

/* --- Functions. as is working memory. --- */

/* Only checks and assembles it */
enum runtime_err runtime_check_function(const char *src, size_t len, struct fasm *as);

/* Runs it once, right now, starting with args in ctx.s. Its shared values are only in result, like
 * ctx.s and last_fail.
 */
enum runtime_err runtime_call_function(const char *src, size_t len, const int32_t args[FN_NUM_STATE], struct fasm *as,
    struct runtime_info *result);

/* --- Rules --- */

struct runtime_source {
    const char *s;
    size_t len;
};

/* Replaces the rule with the same name. calls: the functions of its call actions. Their state is kept
 * from call to call. If one is wrong, failed is its index, and nothing was changed.
 */
enum runtime_err runtime_start_rule(const char *name, const struct rule *rule, const struct runtime_source *calls,
    size_t num_calls, struct fasm *as, size_t *failed);

/* Ends a rule and switches its pins off */
enum runtime_err runtime_stop_rule(const char *name);

/* i < RUNTIME_MAX_RULES. False if it is not used. */
bool runtime_get_rule(size_t i, struct runtime_info *info);
bool runtime_find_rule(const char *name, struct runtime_info *info);

/* --- What conditions can read: time_ms, clock (minutes of the day), the values of
 * devices.h and the shared values ---
 */

/* Returns -1 if there is none with this name. The number is valid while a rule uses it. */
int runtime_find_input(const char *name);
/* Its bit in vars_in, 0 if it always has a value */
uint32_t runtime_input_vars(int input);
/* All names, each with a space in front */
void runtime_input_names(char *buf, size_t cap);

/* A value that functions write and others read: .out in assembly. Rules that read it only run while it
 * has one; without one, their pins are off.
 */
struct runtime_var {
    char name[FASM_MAX_VAR + 1];
    char writer[FASM_MAX_NAME + 1]; /* a rule; empty if it was stopped */
    bool valid;
    int32_t value;
};

/* i < FASM_MAX_VARS. False if it is not used. */
bool runtime_get_var(size_t i, struct runtime_var *var);

/* --- For the actions of rules, only while they run --- */

/* In thousandths. False if it has no value now. */
bool runtime_input_value(int input, int64_t *milli);
/* False if it failed */
bool runtime_run_function(int index);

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
