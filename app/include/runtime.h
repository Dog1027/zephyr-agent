/* Runs the rules, each in a thread of its own, with the functions that they use, see functions.h */
#ifndef RUNTIME_H
#define RUNTIME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "base.h"
#include "rule.h"

#define RUNTIME_MAX_RULES    12
#define RUNTIME_MAX_FAILS    3 /* consecutive failures before a rule is stopped */
#define RUNTIME_ROUND_MS     10
#define RUNTIME_VALUE_MS     1000 /* conditions run their functions as often as this, like sensors */

enum runtime_err {
    RUNTIME_OK = 0,
    RUNTIME_E_FULL,
    RUNTIME_E_NOT_FOUND,
};

struct runtime_info {
    char name[APP_MAX_NAME + 1];
    uint32_t period_ms;
    bool once; /* ends by itself */
    bool disabled; /* after too many failures */
    bool waiting; /* because something that it reads has no value */
    uint32_t gpio_used;
    /* Of its functions */
    uint32_t runs;
    uint32_t fails;
    int32_t last_fail; /* the N of the last "fail N", FUNCTIONS_TIMEOUT, or 0 if none */
    uint8_t slot[RULE_MAX_CALLS]; /* see functions.h */
    /* Those that its conditions use */
    struct {
        char name[APP_MAX_NAME + 1]; /* empty: none */
        bool valid;
        int32_t value;
    } value[RULE_MAX_CALLS];
};

/* Starts the watchdog */
int runtime_init(void);

/* --- Rules --- */

/* Replaces the rule with the same name. slots: where the functions of calls are, in the same order. Their state is kept
 * from call to call. They are freed when the rule ends, or if there is an error; then nothing was changed.
 */
enum runtime_err runtime_start_rule(const char *name, const struct rule *rule, const struct rule_calls *calls,
    const uint8_t slots[RULE_MAX_CALLS]);

/* The rules that use a loaded function: starts with *i = 0, returns the next one with its call, or NULL */
const char *runtime_next_rule_using(const char *function, size_t *i, const struct rule_call **call);
/* Calls replace() for each slot with this function, while its rule does not run. The rules otherwise go on as before. One
 * that was stopped after failures starts again.
 */
void runtime_update_function(const char *function, void (*replace)(uint8_t slot));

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

#endif
