/* The command function: those that the LLM loads, and the built-in ones. They only run with
 * call, here or in a rule.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "builtins.h"
#include "commands.h"
#include "shell.h"
#include "console.h"
#include "function_list.h"
#include "isa.h"
#include "rule_list.h"
#include "runtime.h"

struct fasm command_fasm;

/* "error: line 5 "li a7, 3": ". LLMs are bad at counting lines, so quote it. */
int command_print_error(const struct shell *sh, enum runtime_err err, const char *source, size_t len)
{
    const struct fasm *as = &command_fasm;
    const char *end = source + len;

    if (err == RUNTIME_E_FULL) {
        shell_print(sh, "error: there are too many rules or functions in them, see status. Delete one first");
        return -EBUSY;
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

/* --- load --- */

static const struct fasm_builtin *find_builtin(const char *name)
{
    for (size_t i = 0; i < NUM_BUILTINS; i++) {
        if (strcmp(name, builtins[i].name) == 0) {
            return &builtins[i];
        }
    }
    return NULL;
}

/* The facts come from the function itself, not from the LLM */
static bool user_agrees(const struct shell *sh, const char *source, size_t len)
{
    const struct fasm *as = &command_fasm;

    printk("\n--- function %s ---\nControls: ", as->name);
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

/* The rules that use it can only go on with a new version that gets the same numbers. Returns like a command. */
static int check_users(const struct shell *sh, bool *used)
{
    const struct fasm *as = &command_fasm;
    const struct rule_call *call;
    const char *rule;
    size_t i = 0;

    *used = false;
    while ((rule = runtime_next_user(as->name, &i, &call)) != NULL) {
        *used = true;
        if (call->num_args != as->num_args) {
            shell_print(sh, "error: rule %s uses %s with %u numbers, but this version needs %u. Use another name for it, or "
                "delete the rule first with rule rm %s", rule, as->name, call->num_args, as->num_args, rule);
            return -EINVAL;
        }
    }
    return 0;
}

/* Those that run get the new version at once, and saved ones also after a restart */
static void update_users(const struct shell *sh)
{
    const char *name = command_fasm.name, *rule, *before = NULL;
    const struct rule_call *call;
    size_t i = 0;
    int ret = 0;

    runtime_update_function(&command_fasm);
    for (size_t k = 0; k < RULE_LIST_MAX; k++) {
        const char *saved = rule_list_name(k) != NULL ? rule_list_saved_command(rule_list_name(k)) : NULL;

        if (saved != NULL && rule_list_uses(saved, name)) {
            ret = function_list_save(name);
            break;
        }
    }
    shell_fprintf(sh, SHELL_NORMAL, "ok: the new version of %s is loaded, and these rules use it from now on:", name);
    while ((rule = runtime_next_user(name, &i, &call)) != NULL) {
        if (rule != before) {
            shell_fprintf(sh, SHELL_NORMAL, " %s", rule);
        }
        before = rule;
    }
    if (ret != 0) {
        shell_fprintf(sh, SHELL_NORMAL, ". But it cannot be saved (%d), so after a restart they use the old one", ret);
    }
    shell_print(sh, ". To run it once: function call %s%s", name, command_fasm.num_args > 0 ? " NUMBER..." : "");
}

static int load(const struct shell *sh, const char *source, size_t len)
{
    const char *name = command_fasm.name;
    enum runtime_err err = runtime_check_function(source, len, &command_fasm);
    bool used;
    int ret;

    if (err != RUNTIME_OK) {
        return command_print_error(sh, err, source, len);
    }
    if (find_builtin(name) != NULL) {
        shell_print(sh, "error: %s is a function of the firmware, use another name", name);
        return -EINVAL;
    }
    ret = check_users(sh, &used);
    if (ret != 0) {
        return ret;
    }
    /* If rules use it, loading also starts it */
    if (!user_agrees(sh, source, len) || (used && !command_confirm_pins(sh, command_fasm.gpio_used))) {
        return -ECANCELED;
    }
    ret = function_list_add(name, source, len);
    if (ret == -E2BIG) {
        shell_print(sh, "error: the function is longer than %d bytes, make it shorter", FUNCTION_LIST_MAX_SOURCE);
        return ret;
    }
    if (ret != 0) {
        shell_print(sh, "error: there is no room for more functions, see status. Delete one with function rm");
        return ret;
    }
    if (used) {
        update_users(sh);
        return 0;
    }
    if (command_fasm.num_args > 0) {
        shell_print(sh, "ok: function %s is loaded, but not running. It needs %u numbers. To run it once: function call %s "
            "NUMBER..., also with values such as temp.die_temp. In a rule: rule create NAME every 1 do call %s NUMBER...",
            name, command_fasm.num_args, name, name);
        return 0;
    }
    shell_print(sh, "ok: function %s is loaded, but not running. To run it once: function call %s. To use its result in a "
        "condition: rule create NAME when %s -lt NUMBER do ACTIONS else ACTIONS. To run it again and again: rule create "
        "NAME every 1 do call %s", name, name, name, name);
    return 0;
}

static void print_manual(const struct shell *sh)
{
    shell_print(sh, SHELL_MANUAL_TITLE);
    shell_print(sh, "A function gets numbers and returns one number. The first line is .func NAME, a verb and what it gives, "
        "such as measure_distance_cm. The result is a whole number; there is nothing to print. fail N "
        "ends it without a result, for example if a device does not answer. It gets the numbers "
        "of function call NAME NUMBER... A function cannot read sensors, so give it their values like numbers: function "
        "call NAME temp.die_temp.\n"
        "function load only loads it. function call NAME runs it once. In the condition of a rule, its name is a value "
        "like a sensor, and the rule runs it every second by itself: rule create near when measure_distance_cm -lt 20 do "
        "pin led on else pin led off. Leave limits to the rule.");
    shell_fprintf(sh, SHELL_NORMAL, "%s", isa_manual);
    for (size_t i = 0; i < NUM_BUILTINS; i++) {
        shell_print(sh, "%s%s", builtins[i].name, builtins[i].help);
    }
    shell_print(sh, "%s", isa_example);
    /* Without this, LLMs take the example for their own function and say that it is loaded */
    shell_print(sh, "\nThis was only the manual: nothing is loaded yet. Next, call the tool shell with your "
                    "own function as the command, and run it in the next line:\nfunction load <<EOF\n.func "
                    "name\n...\nEOF\nfunction call name");
}

static int cmd_manual(const struct shell *sh, size_t argc, char **argv)
{
    print_manual(sh);
    return SHELL_CMD_HELP_PRINTED;
}
SHELL_SUBCMD_ADD((function), manual, NULL, "function manual - the assembly manual, read it before function load",
    cmd_manual, 1, 0);

static int cmd_load(const struct shell *sh, size_t argc, char **argv)
{
    const char *start = strstr(command_input.body, ".func");
    const char *end = command_input.body + command_input.len;
    const char *last = end;

    if (!command_input.knows_manual) {
        shell_print(sh, "Not loaded yet, because you have not read the manual. Here it is. Write the "
                        "function according to it and use function load again.");
        print_manual(sh);
        return SHELL_CMD_HELP_PRINTED;
    }
    if (start == NULL || start >= end) {
        shell_print(sh, "error: no function. After function load <<EOF, write the lines of the function, "
                        "starting with .func, then EOF");
        return -EINVAL;
    }
    /* Without the line of the end mark, which is the last one unless it was forgotten */
    while (last > start && last[-1] != '\n') {
        last--;
    }
    if (last == start || strncmp(last + strspn(last, " \t"), isa_return, strlen(isa_return)) == 0) {
        last = end;
    }
    return load(sh, start, (size_t)(last - start));
}
SHELL_SUBCMD_ADD((function), load, NULL, "function load <<EOF - only for calculations and very fast signals: load the assembly "
    "function in the next lines, up to EOF. It runs with function call, or in a rule", cmd_load, 1, 1);

/* --- call: loaded functions, and those of builtins.h that they use --- */

/* Pins have a command that asks the user and knows which function uses them */
static bool is_for_shell(const struct fasm_builtin *builtin)
{
    return (builtin->flags & (FASM_BUILTIN_USES_PIN | FASM_BUILTIN_NOT_IN_SHELL)) == 0;
}

static void print_builtins(const struct shell *sh)
{
    for (size_t i = 0; i < NUM_BUILTINS; i++) {
        if (is_for_shell(&builtins[i])) {
            shell_print(sh, "%s%s", builtins[i].name, builtins[i].help);
        }
    }
}

static int print_no_function_to_call(const struct shell *sh, const char *name)
{
    shell_fprintf(sh, SHELL_NORMAL, "error: there is no '%s' to call, only", name);
    for (size_t i = 0; function_list_name(i) != NULL; i++) {
        shell_fprintf(sh, SHELL_NORMAL, " %s,", function_list_name(i));
    }
    shell_print(sh, " and:");
    print_builtins(sh);
    return -ENOENT;
}

static int parse_numbers(const struct shell *sh, size_t argc, char **argv, int32_t *out)
{
    for (size_t i = 0; i < argc; i++) {
        struct rule_arg arg;
        int64_t milli;

        if (!rule_parse_arg(argv[i], &arg)) {
            shell_print(sh, "error: '%s' is not a number: decimal, hexadecimal with 0x, or a value such as temp.die_temp",
                argv[i]);
            return -EINVAL;
        }
        if (arg.is_input && !runtime_input_value(arg.value, &milli)) {
            shell_print(sh, "error: %s has no value now", argv[i]);
            return -EIO;
        }
        out[i] = arg.is_input ? runtime_round(milli) : arg.value;
    }
    return 0;
}

int command_find_builtin(const struct shell *sh, const char *name, size_t num_args, const struct fasm_builtin **builtin)
{
    *builtin = find_builtin(name);
    if (*builtin == NULL || !is_for_shell(*builtin)) {
        return print_no_function_to_call(sh, name);
    }
    if (num_args != (*builtin)->num_args) {
        shell_print(sh, "error: %s needs %u numbers: %s%s", name, (*builtin)->num_args, name, (*builtin)->help);
        return -EINVAL;
    }
    return 0;
}

int command_check_args(const struct shell *sh, size_t num_args)
{
    const struct fasm *as = &command_fasm;

    if (num_args == as->num_args) {
        return 0;
    }
    if (as->num_args == 0) {
        shell_print(sh, "error: %s uses no numbers, but got %u", as->name, (unsigned int)num_args);
    }
    else {
        shell_print(sh, "error: %s needs %u numbers, but got %u: it reads %s to %s without writing them before. For example "
            "function call %s 25, or a sensor value such as temp.die_temp. Conditions give no numbers", as->name, as->num_args,
            (unsigned int)num_args, isa_arg_name(0), isa_arg_name(as->num_args - 1U), as->name);
    }
    return -EINVAL;
}

static int call_builtin(const struct shell *sh, const struct fasm_builtin *builtin, const int32_t *a, int32_t *result)
{
    builtins_begin();
    *result = builtins_dispatch(a[0], a[1], a[2], a[3], a[4], a[5], a[6], (uint32_t)(builtin - builtins));
    if (*result == -1) {
        shell_print(sh, "error: %s returned -1. %s%s", builtin->name, builtin->name, builtin->help);
        return -EIO;
    }
    return 0;
}

static int print_result(const struct shell *sh, const struct runtime_info *result)
{
    if (result->last_fail == RUNTIME_TIMEOUT) {
        shell_print(sh, "error: %s was stopped because it ran longer than about 100 ms. Is there an endless loop?",
            result->name);
        return -ENOEXEC;
    }
    if (result->last_fail != 0) {
        shell_print(sh, "error: %s stopped with fail %d", result->name, (int)result->last_fail);
        return -EIO;
    }
    shell_print(sh, "ok: %s returned %d", result->name, (int)result->result);
    return 0;
}

static int call_function(const struct shell *sh, const char *name, const char *source, size_t len, size_t num_args,
    char **argv)
{
    int32_t args[FASM_MAX_ARGS] = { 0 };
    struct runtime_info result;
    enum runtime_err err = runtime_check_function(source, len, &command_fasm);
    int ret = parse_numbers(sh, num_args, argv, args);

    if (ret != 0) {
        return ret;
    }
    if (err == RUNTIME_OK) {
        ret = command_check_args(sh, num_args);
        if (ret != 0) {
            return ret;
        }
        if (!command_confirm_pins(sh, command_fasm.gpio_used)) {
            return -ECANCELED;
        }
        err = runtime_call_function(source, len, args, &command_fasm, &result);
    }
    return err == RUNTIME_OK ? print_result(sh, &result) : command_print_error(sh, err, source, len);
}

static int cmd_call(const struct shell *sh, size_t argc, char **argv)
{
    size_t len;
    const char *source = function_list_source(argv[1], &len);
    const struct fasm_builtin *builtin;
    int32_t a[FASM_MAX_ARGS] = { 0 }, result;
    int ret;

    if (source != NULL) {
        return call_function(sh, argv[1], source, len, argc - 2, argv + 2);
    }
    ret = command_find_builtin(sh, argv[1], argc - 2, &builtin);
    ret = ret != 0 ? ret : parse_numbers(sh, argc - 2, argv + 2, a);
    ret = ret != 0 ? ret : call_builtin(sh, builtin, a, &result);
    if (ret == 0) {
        shell_print(sh, "ok: %s returned %d (0x%x)", builtin->name, (int)result, (unsigned int)result);
    }
    return ret;
}
SHELL_SUBCMD_ADD((function), call, NULL, "function call NAME [NUMBER...] - run a loaded function or one of the firmware once. "
    "Numbers are decimal, hexadecimal with 0x, or values such as temp.die_temp, rounded. Of the firmware: see function manual", cmd_call, 2, FASM_MAX_ARGS);

/* --- save, rm, list --- */

static int print_no_function(const struct shell *sh, const char *name, const char *for_rules)
{
    if (rule_list_command(name) != NULL) {
        shell_print(sh, "error: %s is a rule, not a function. %s", name, for_rules);
    }
    else {
        shell_fprintf(sh, SHELL_NORMAL, "error: there is no function '%s', only", name);
        for (size_t i = 0; function_list_name(i) != NULL; i++) {
            shell_fprintf(sh, SHELL_NORMAL, " %s", function_list_name(i));
        }
        shell_print(sh, "");
    }
    return -ENOENT;
}

static int cmd_rm(const struct shell *sh, size_t argc, char **argv)
{
    const char *name = argv[1];
    char hint[FASM_MAX_NAME + 40];
    int ret = function_list_remove(name);

    if (ret == -ENOENT) {
        snprintf(hint, sizeof(hint), "To delete it: rule rm %s", name);
        return print_no_function(sh, name, hint);
    }
    if (ret != 0) {
        shell_print(sh, "error: cannot write to the flash, so %s may be there again after a restart", name);
        return -EIO;
    }
    shell_print(sh, "ok: function %s is deleted", name);
    for (size_t i = 0; i < RULE_LIST_MAX; i++) {
        const char *rule = rule_list_name(i);

        if (rule != NULL && rule_list_saved_command(rule) != NULL && rule_list_uses(rule_list_saved_command(rule), name)) {
            shell_print(sh, "Rule %s uses it, so it only goes on until the board restarts", rule);
        }
    }
    return 0;
}
SHELL_SUBCMD_ADD((function), rm, NULL, "function rm NAME - delete a loaded function", cmd_rm, 2, 0);

static int cmd_save(const struct shell *sh, size_t argc, char **argv)
{
    const char *name = argv[1];
    int ret = function_list_save(name);

    if (ret == -ENOENT) {
        return print_no_function(sh, name, "Rules of rule create are always saved, those of rule test never");
    }
    if (ret != 0) {
        shell_print(sh, "error: cannot write to the flash (%d)", ret);
        return ret;
    }
    shell_print(sh, "ok: function %s is saved, it is still there after a restart", name);
    return 0;
}
SHELL_SUBCMD_ADD((function), save, NULL, "function save NAME - only if the user asks: keep a loaded function over a restart. "
    "Those that rules use are kept anyway", cmd_save, 2, 0);

void command_print_functions(const struct shell *sh)
{
    static const char *const states[] = {
        [FUNCTION_LOADED] = "not saved",
        [FUNCTION_CHANGED] = "an older version is saved",
        [FUNCTION_SAVED] = "saved",
    };

    for (size_t i = 0; function_list_name(i) != NULL; i++) {
        shell_print(sh, "function %s: %s", function_list_name(i), states[function_list_state(function_list_name(i))]);
    }
}

static int cmd_list(const struct shell *sh, size_t argc, char **argv)
{
    command_print_functions(sh);
    shell_print(sh, "Of the firmware:");
    print_builtins(sh);
    return 0;
}
SHELL_SUBCMD_ADD((function), list, NULL, "function list - all functions", cmd_list, 1, 0);

SHELL_SUBCMD_SET_CREATE(function_commands, (function));
SHELL_CMD_REGISTER(function, &function_commands, "assembly functions", NULL);
