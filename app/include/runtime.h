/* Loads checked functions into RAM and calls them once or periodically */
#ifndef RUNTIME_H
#define RUNTIME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "names.h"
#include "fasm.h"

#define RUNTIME_MAX_FUNCS 8
#define RUNTIME_MAX_FAILS 3 /* consecutive failures before a function is disabled */

enum runtime_err {
    RUNTIME_OK = 0,
    RUNTIME_E_ASM, /* details in struct fasm */
    RUNTIME_E_FULL,
    RUNTIME_E_NOT_FOUND,
    RUNTIME_E_NO_VALUE, /* a shared value that it reads */
};

struct runtime_info {
    char name[FASM_MAX_NAME + 1];
    uint32_t period_ms;
    uint32_t gpio_used;
    uint32_t runs;
    uint32_t fails;
    int32_t last_fail; /* N of the last "fail N", 0 if none */
    bool disabled;
    bool waiting; /* not called, because a shared value has no value */
    uint32_t vars_in; /* shared values that it reads, bits are indexes */
    int32_t s[FN_NUM_STATE];
};

/* Starts the loop thread and the watchdog */
int runtime_init(void);

/* Check, assemble and register a function, replacing one with the same name.
 * Running functions are not affected if this fails. as is working memory.
 */
enum runtime_err runtime_load(const char *src, size_t len, struct fasm *as);

/* The same for a function without .period: calls it once, right now, and forgets it. Its pins
 * stay as it left them. result->s and last_fail are the result.
 */
enum runtime_err runtime_run_once(const char *src, size_t len, struct fasm *as,
    struct runtime_info *result);

/* Check and assemble without loading, including conflicts with the pins of other
 * functions. Returns RUNTIME_OK, RUNTIME_E_ASM or RUNTIME_E_FULL.
 */
enum runtime_err runtime_check(const char *src, size_t len, struct fasm *as);

/* Stop a function and switch its pins off */
enum runtime_err runtime_remove(const char *name);

/* Copies table entry i, 0 to RUNTIME_MAX_FUNCS - 1. False if it is empty. */
bool runtime_get(size_t i, struct runtime_info *info);
bool runtime_find(const char *name, struct runtime_info *info);

/* A value that one function writes and others read: .out in assembly. Those that read it are only
 * called while it has a value; without one, their pins are off.
 */
struct runtime_var {
    char name[FASM_MAX_VAR + 1];
    char writer[FASM_MAX_NAME + 1]; /* empty if it was removed or stopped */
    bool valid;
    int32_t value;
};

/* i < FASM_MAX_VARS. False if it is not used. */
bool runtime_get_var(size_t i, struct runtime_var *var);

/* Sets a pin directly. If a function uses it, returns false and its name. */
bool runtime_set_pin(uint8_t gpio, bool on, char owner[FASM_MAX_NAME + 1]);

/* For the functions that programs call: name of the program that is just running */
const char *runtime_running(void);

#ifdef CONFIG_APP_SELFTEST
size_t runtime_slots_used(void);
/* Registers unchecked machine code, to test the crash handling */
void runtime_inject(const char *name, const uint32_t *code, size_t num_words);
#endif

#endif
