#include "function_load.h"

#include <errno.h>
#include <string.h>

#include "function_list.h"
#include "isa.h"
#include "rules.h"

/* Working memory of the assembler */
static struct fasm as;

const struct fasm *function_assembled(void)
{
    return &as;
}

static int assemble(const char *source, size_t len)
{
    return fasm_assemble(&as, &fn_env, source, len) == FASM_OK ? 0 : -ENOEXEC;
}

/* --- Loading --- */

/* The rules that use it can only go on with a new version that gets the same numbers */
static int check_rules(struct function_loaded *loaded)
{
    size_t i = 0;

    while ((loaded->rule = rules_next_using(as.name, &i, &loaded->rule_args)) != NULL) {
        loaded->used = true;
        if (loaded->rule_args != as.num_args) {
            return -EINVAL;
        }
    }
    return 0;
}

static void replace(uint8_t slot)
{
    function_replace(slot, &as);
}

int function_load(const char *source, size_t len, struct function_loaded *loaded)
{
    size_t i = 0;
    int ret = assemble(source, len);

    memset(loaded, 0, sizeof(*loaded));
    if (ret == 0 && function_builtin(as.name) != NULL) {
        ret = -EEXIST;
    }
    ret = ret != 0 ? ret : check_rules(loaded);
    ret = ret != 0 ? ret : function_list_add(as.name, source, len);
    if (ret == 0 && loaded->used) {
        /* Those that run get the new version at once, and saved ones also after a restart */
        rules_update_function(as.name, replace);
        if (rules_next_saved_using(as.name, &i) != NULL) {
            loaded->save_error = function_list_save(as.name);
        }
    }
    return ret;
}

/* --- Calling --- */

static int assemble_for(const char *source, size_t len, size_t num_args)
{
    int ret = assemble(source, len);

    return ret == 0 && as.num_args != num_args ? -EINVAL : ret;
}

int function_call(const char *name, size_t num_args, const int32_t args[FASM_MAX_ARGS], struct function_outcome *outcome)
{
    size_t len;
    const char *source = function_list_source(name, &len);
    int ret = source != NULL ? assemble_for(source, len, num_args) : -ENOENT;

    if (ret == 0) {
        function_run_once(&as, args, outcome);
    }
    return ret;
}

/* A loaded function, or one that calls one of the firmware */
int functions_prepare(const char *name, size_t num_args, uint8_t *slot)
{
    static char generated[256];
    const struct fasm_builtin *builtin;
    size_t len;
    const char *source = function_list_source(name, &len);
    int ret;

    if (source == NULL) {
        ret = function_find_builtin(name, num_args, &builtin);
        if (ret != 0) {
            return ret;
        }
        isa_write_call(generated, sizeof(generated), name, num_args);
        source = generated;
        len = strlen(generated);
    }
    ret = assemble_for(source, len, num_args);
    if (ret != 0) {
        return ret;
    }
    ret = function_install(&as);
    if (ret < 0) {
        return -EBUSY;
    }
    *slot = (uint8_t)ret;
    return 0;
}

/* --- Those of the firmware --- */

const struct fasm_builtin *function_builtin(const char *name)
{
    for (size_t i = 0; i < NUM_BUILTINS; i++) {
        if (strcmp(name, builtins[i].name) == 0) {
            return &builtins[i];
        }
    }
    return NULL;
}

bool function_builtin_is_for_shell(const struct fasm_builtin *builtin)
{
    return (builtin->flags & (FASM_BUILTIN_USES_PIN | FASM_BUILTIN_NOT_IN_SHELL)) == 0;
}

int function_find_builtin(const char *name, size_t num_args, const struct fasm_builtin **builtin)
{
    *builtin = function_builtin(name);
    if (*builtin == NULL || !function_builtin_is_for_shell(*builtin)) {
        return -ENOENT;
    }
    return num_args == (*builtin)->num_args ? 0 : -EINVAL;
}

int32_t function_call_builtin(const struct fasm_builtin *builtin, const int32_t args[FASM_MAX_ARGS])
{
    int32_t result;

    builtins_begin(FUNCTION_ONCE, "call");
    result = builtins_dispatch(args[0], args[1], args[2], args[3], args[4], args[5], args[6],
        (uint32_t)(builtin - builtins));
    builtins_end(FUNCTION_ONCE);
    return result;
}
