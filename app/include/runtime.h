/* Runs checked programs from RAM: once, or again and again as a job */
#ifndef RUNTIME_H
#define RUNTIME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "names.h"
#include "fasm.h"

#define RUNTIME_MAX_JOBS  8
#define RUNTIME_ENTRIES   (RUNTIME_MAX_JOBS + 1) /* the last one is for runtime_call() */
#define RUNTIME_TIMEOUT   256 /* instead of the N of fail: it ran longer than about 100 ms */
#define RUNTIME_MAX_FAILS 3 /* consecutive failures before a job is stopped */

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
    int32_t last_fail; /* N of the last "fail N", RUNTIME_TIMEOUT, or 0 if none */
    bool disabled;
    bool waiting; /* not called, because a shared value has no value */
    uint32_t vars_in; /* shared values that it reads, bits are indexes */
    int32_t s[FN_NUM_STATE];
    int32_t var[FASM_MAX_VARS]; /* shared values */
};

/* Starts the loop thread and the watchdog */
int runtime_init(void);

/* Checks and assembles a program, and runs it every period_ms: a multiple of FASM_PERIOD_STEP. It
 * replaces the job with the same name. Running jobs are not affected if this fails. as is working
 * memory.
 */
enum runtime_err runtime_start(const char *src, size_t len, uint32_t period_ms, struct fasm *as);

/* Runs it once, right now, starting with args in ctx.s. Its pins stay as it left them, and nobody
 * else gets its shared values: they are in result, like ctx.s and last_fail.
 */
enum runtime_err runtime_call(const char *src, size_t len, const int32_t args[FN_NUM_STATE], struct fasm *as,
    struct runtime_info *result);

/* Only checks and assembles it. That a pin or a shared value belongs to a job is no error here. */
enum runtime_err runtime_check(const char *src, size_t len, struct fasm *as);

/* Stops a job and switches its pins off */
enum runtime_err runtime_stop(const char *name);

/* Copies table entry i, 0 to RUNTIME_MAX_JOBS - 1. False if it is empty. */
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
