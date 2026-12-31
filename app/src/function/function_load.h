/* Loads and calls functions by name: what the command function does, without its texts. For the main thread only. */
#ifndef FUNCTION_LOAD_H
#define FUNCTION_LOAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "builtins.h"
#include "function_exec.h"

/* What was assembled last, by one of the functions below or functions_prepare(): also the reason of an error */
const struct fasm *function_assembled(void);

struct function_loaded {
    bool used; /* by active rules, which use the new version now */
    int save_error; /* then saved rules use the old one after a restart */
    /* For -EINVAL */
    const char *rule;
    size_t rule_args;
};

/* Checks and keeps it. Replaces the one with the same name, also in the rules that use it. Returns
 *   -ENOEXEC  see function_assembled()
 *   -EEXIST   a function of the firmware has this name
 *   -EINVAL   a rule uses it with another number of arguments
 *   -E2BIG, -ENOSPC  see function_list_add()
 */
int function_load(const char *source, size_t len, struct function_loaded *loaded);

/* Runs a loaded function once. Returns -ENOENT if there is none, -ENOEXEC, or -EINVAL if it needs another number of
 * arguments, otherwise outcome says how it ended.
 */
int function_call(const char *name, size_t num_args, const int32_t args[FASM_MAX_ARGS], struct function_outcome *outcome);

/* --- Those of the firmware, see builtins.h --- */

/* NULL if there is none */
const struct fasm_builtin *function_builtin(const char *name);
/* Whether it makes sense outside of a function. Pins have the command led. */
bool function_builtin_is_for_shell(const struct fasm_builtin *builtin);
/* One that is, for this number of arguments. Returns -ENOENT or -EINVAL otherwise. */
int function_find_builtin(const char *name, size_t num_args, const struct fasm_builtin **builtin);
/* Its result, -1 if it failed */
int32_t function_call_builtin(const struct fasm_builtin *builtin, const int32_t args[FASM_MAX_ARGS]);

#endif
