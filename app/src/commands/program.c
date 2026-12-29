/* Programs of the LLM: load, call, save, rm. They only run with call, or with start in job.c. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "calls.h"
#include "commands.h"
#include "console.h"
#include "isa.h"
#include "programs.h"
#include "runtime.h"

struct fasm command_fasm;

/* "error: line 5 "li a7, 3": ". LLMs are bad at counting lines, so quote it. */
int command_print_error(const struct shell *sh, enum runtime_err err, const char *source, size_t len)
{
    const struct fasm *as = &command_fasm;
    const char *end = source + len;

    if (err == RUNTIME_E_FULL) {
        shell_print(sh, "error: %d are already running, stop one first", RUNTIME_MAX_JOBS);
        return -EBUSY;
    }
    if (err == RUNTIME_E_NO_VALUE) {
        shell_print(sh, "error: a shared value that it reads has no value yet, see status");
        return -EIO;
    }
    if (as->err_line == 0) {
        shell_print(sh, "error: %s: %s", fasm_err_name(as->err), as->err_msg);
        return -ENOEXEC;
    }
    for (unsigned int i = 1; i < as->err_line; i++) {
        const char *next = memchr(source, '\n', (size_t)(end - source));

        source = next != NULL ? next + 1 : end;
    }
    while (source < end && (*source == ' ' || *source == '\t')) {
        source++;
    }
    len = 0;
    while (source + len < end && len < 80 && source[len] != '\r' && source[len] != '\n') {
        len++;
    }
    shell_print(sh, "error: line %u \"%.*s\": %s: %s", as->err_line, (int)len, source,
        fasm_err_name(as->err), as->err_msg);
    return -ENOEXEC;
}

int command_no_program(const struct shell *sh, const char *name)
{
    shell_fprintf(sh, SHELL_NORMAL, "error: there is no program '%s'", name);
    for (size_t i = 0; programs_name(i) != NULL; i++) {
        shell_fprintf(sh, SHELL_NORMAL, "%s %s", i == 0 ? ", only:" : "", programs_name(i));
    }
    shell_print(sh, ". Load it first");
    return -ENOENT;
}

/* --- load --- */

static const struct fasm_call *find_call(const char *name)
{
    for (size_t i = 0; i < NUM_CALLS; i++) {
        if (strcmp(name, calls[i].name) == 0) {
            return &calls[i];
        }
    }
    return NULL;
}

/* The facts come from the program itself, not from the LLM */
static bool user_agrees(const struct shell *sh, const char *source, size_t len)
{
    const struct fasm *as = &command_fasm;

    printk("\n--- program %s ---\nControls: ", as->name);
    for (size_t i = 0; i < NUM_PINS; i++) {
        if ((as->gpio_used & BIT(pins[i].gpio)) != 0) {
            printk("%s (GPIO%u) ", pins[i].name, pins[i].gpio);
        }
    }
    printk("%s\n%.*s\n", as->gpio_used == 0 ? "no pins" : "", (int)len, source);
    if (!console_confirm("Load it?")) {
        shell_print(sh, "The user refused.");
        return false;
    }
    return true;
}

static int load(const struct shell *sh, const char *source, size_t len)
{
    const char *name = command_fasm.name;
    enum runtime_err err = runtime_check(source, len, &command_fasm);
    struct runtime_info job;
    int ret;

    if (err != RUNTIME_OK) {
        return command_print_error(sh, err, source, len);
    }
    if (find_call(name) != NULL) {
        shell_print(sh, "error: %s is a function of the firmware, use another name", name);
        return -EINVAL;
    }
    if (!user_agrees(sh, source, len)) {
        return -ECANCELED;
    }
    ret = programs_add(name, source, len);
    if (ret == -E2BIG) {
        shell_print(sh, "error: the program is longer than %d bytes, make it shorter", PROGRAMS_MAX_SOURCE);
        return ret;
    }
    if (ret != 0) {
        shell_print(sh, "error: there is no room for more programs, see status. Delete one with rm");
        return ret;
    }
    shell_print(sh, "ok: program %s is loaded, but not running. Run it once with call %s, or again and again with "
                    "start %s MS", name, name, name);
    if (runtime_find(name, &job)) {
        shell_print(sh, "The old version goes on until you use start again: start %s %u", name,
            (unsigned int)job.period_ms);
    }
    return 0;
}

static int cmd_load(const struct shell *sh, size_t argc, char **argv)
{
    const char *start = strstr(command_input.body, ".func");
    const char *end = command_input.body + command_input.len;
    const char *last = end;

    if (!command_input.knows_manual) {
        shell_print(sh, "Not loaded yet, because you have not read the manual. Here it is. Write the "
                        "program according to it and use load again.");
        command_print_manual(sh);
        return SHELL_CMD_HELP_PRINTED;
    }
    if (start == NULL || start >= end) {
        shell_print(sh, "error: no program. After load <<EOF, write the lines of the program, "
                        "starting with .func, then EOF");
        return -EINVAL;
    }
    /* Without the line of the end mark, which is the last one unless it was forgotten */
    while (last > start && last[-1] != '\n') {
        last--;
    }
    if (last == start || strncmp(last + strspn(last, " \t"), "ret", 3) == 0) {
        last = end;
    }
    return load(sh, start, (size_t)(last - start));
}
SHELL_CMD_ARG_REGISTER(load, NULL, "loads a program", cmd_load, 1, 1);

/* --- call: programs, and the functions of calls.h that they use --- */

/* Pins have a command that asks the user and knows which program uses them */
static bool is_for_shell(const struct fasm_call *call)
{
    return (call->flags & (FASM_CALL_USES_PIN | FASM_CALL_PROGRAM_ONLY)) == 0;
}

static int print_functions(const struct shell *sh, const char *name)
{
    shell_fprintf(sh, SHELL_NORMAL, "error: there is no '%s' to call, only", name);
    for (size_t i = 0; programs_name(i) != NULL; i++) {
        shell_fprintf(sh, SHELL_NORMAL, " %s,", programs_name(i));
    }
    shell_print(sh, " and:");
    for (size_t i = 0; i < NUM_CALLS; i++) {
        if (is_for_shell(&calls[i])) {
            shell_print(sh, "%s - %s", calls[i].name, calls[i].help);
        }
    }
    return -ENOENT;
}

/* A number as in assembly, or a pin */
static bool parse_value(const char *s, int32_t *out)
{
    const struct fasm_pin *pin = names_find_pin(s);
    char *end;
    long long value;

    if (pin != NULL) {
        *out = pin->gpio;
        return true;
    }
    value = strtoll(s, &end, strncmp(s, "0x", 2) == 0 || strncmp(s, "0X", 2) == 0 ? 16 : 10);
    *out = (int32_t)value;
    return end != s && *end == '\0' && value >= INT32_MIN && value <= UINT32_MAX;
}

static int parse_values(const struct shell *sh, size_t argc, char **argv, int32_t *out)
{
    for (size_t i = 0; i < argc; i++) {
        if (!parse_value(argv[i], &out[i])) {
            shell_print(sh, "error: '%s' is not a number: decimal, or hexadecimal with 0x", argv[i]);
            return -EINVAL;
        }
    }
    return 0;
}

int command_call(const struct shell *sh, size_t argc, char **argv, const struct fasm_call **call, int32_t *a,
    int32_t *result)
{
    int ret;

    *call = find_call(argv[0]);
    if (*call == NULL || !is_for_shell(*call)) {
        return print_functions(sh, argv[0]);
    }
    if (argc - 1 != (*call)->num_args) {
        shell_print(sh, "error: %s needs %u numbers: %s", (*call)->name, (*call)->num_args, (*call)->help);
        return -EINVAL;
    }
    ret = parse_values(sh, argc - 1, argv + 1, a);
    if (ret != 0 || result == NULL) {
        return ret;
    }
    calls_begin();
    *result = calls_dispatch(a[0], a[1], a[2], a[3], a[4], a[5], a[6], (uint32_t)(*call - calls));
    if (*result == -1) {
        shell_print(sh, "error: %s returned -1. %s", (*call)->name, (*call)->help);
        return -EIO;
    }
    return 0;
}

/* s0 to the last one that is not 0, and the shared values that it provides */
static int print_result(const struct shell *sh, const struct runtime_info *result)
{
    size_t n = ARRAY_SIZE(result->s);

    if (result->last_fail == RUNTIME_TIMEOUT) {
        shell_print(sh, "error: %s was stopped because it ran longer than about 100 ms. Is there an endless loop?",
            result->name);
        return -ENOEXEC;
    }
    if (result->last_fail != 0) {
        shell_print(sh, "error: %s stopped with fail %d", result->name, (int)result->last_fail);
        return -EIO;
    }
    while (n > 1 && result->s[n - 1] == 0) {
        n--;
    }
    shell_fprintf(sh, SHELL_NORMAL, "ok: %s returned", result->name);
    for (size_t i = 0; i < n; i++) {
        shell_fprintf(sh, SHELL_NORMAL, " s%u=%d", (unsigned int)i, (int)result->s[i]);
    }
    for (size_t i = 0; i < FASM_MAX_VARS; i++) {
        if ((command_fasm.vars_out & BIT(i)) != 0 && result->var[i] != FN_NO_VALUE) {
            shell_fprintf(sh, SHELL_NORMAL, " %s=%d", command_fasm.vars[i], (int)result->var[i]);
        }
    }
    shell_print(sh, "");
    return 0;
}

static int call_program(const struct shell *sh, const char *name, const char *source, size_t len, size_t num_args,
    char **argv)
{
    int32_t args[FN_NUM_STATE] = { 0 };
    struct runtime_info result;
    enum runtime_err err = runtime_check(source, len, &command_fasm);
    int ret = parse_values(sh, num_args, argv, args);

    if (ret != 0) {
        return ret;
    }
    if (err == RUNTIME_OK) {
        if (!command_confirm_pins(sh, command_fasm.gpio_used)) {
            return -ECANCELED;
        }
        err = runtime_call(source, len, args, &command_fasm, &result);
    }
    return err == RUNTIME_OK ? print_result(sh, &result) : command_print_error(sh, err, source, len);
}

static int cmd_call(const struct shell *sh, size_t argc, char **argv)
{
    size_t len;
    const char *source = programs_source(argv[1], &len);
    const struct fasm_call *call;
    int32_t a[COMMAND_MAX_ARGS] = { 0 }, result;
    int ret;

    if (source != NULL) {
        return call_program(sh, argv[1], source, len, argc - 2, argv + 2);
    }
    ret = command_call(sh, argc - 1, argv + 1, &call, a, &result);
    if (ret == 0) {
        shell_print(sh, "ok: %s returned %d (0x%x)", call->name, (int)result, (unsigned int)result);
    }
    return ret;
}
SHELL_CMD_ARG_REGISTER(call, NULL, "runs a program or a function once", cmd_call, 2, COMMAND_MAX_ARGS);

/* --- save, rm --- */

static int cmd_save(const struct shell *sh, size_t argc, char **argv)
{
    int ret = programs_save(argv[1]);

    if (ret == -ENOENT) {
        return command_no_program(sh, argv[1]);
    }
    if (ret != 0) {
        shell_print(sh, "error: cannot write to the flash (%d)", ret);
        return ret;
    }
    shell_print(sh, "ok: program %s is saved, you can still use it after a restart", argv[1]);
    return 0;
}
SHELL_CMD_ARG_REGISTER(save, NULL, "keeps a program over a restart", cmd_save, 2, 0);

static int cmd_rm(const struct shell *sh, size_t argc, char **argv)
{
    int ret = programs_remove(argv[1]);
    struct runtime_info job;

    if (ret == -ENOENT) {
        return command_no_program(sh, argv[1]);
    }
    if (ret != 0) {
        shell_print(sh, "error: cannot write to the flash (%d)", ret);
        return ret;
    }
    shell_print(sh, "ok: program %s is deleted", argv[1]);
    if (runtime_find(argv[1], &job)) {
        shell_print(sh, "It is still running, stop it with stop %s", argv[1]);
    }
    return 0;
}
SHELL_CMD_ARG_REGISTER(rm, NULL, "deletes a program", cmd_rm, 2, 0);
