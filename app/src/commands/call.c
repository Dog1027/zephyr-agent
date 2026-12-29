/* The functions of calls.h, which programs use, so that they can be tried before a program is
 * written. A new one needs no command of its own.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "calls.h"
#include "commands.h"
#include "isa.h"

#define MAX_ARGS        7
#define INPUT_PERIOD_MS 1000

static bool is_available(const struct fasm_call *call)
{
    /* Pins have a command that asks the user and knows which function uses them */
    return (call->flags & (FASM_CALL_USES_PIN | FASM_CALL_PROGRAM_ONLY)) == 0;
}

static const struct fasm_call *find(const struct shell *sh, const char *name)
{
    for (size_t i = 0; i < NUM_CALLS; i++) {
        if (is_available(&calls[i]) && strcmp(name, calls[i].name) == 0) {
            return &calls[i];
        }
    }
    shell_print(sh, "error: there is no function '%s' to call, only:", name);
    for (size_t i = 0; i < NUM_CALLS; i++) {
        if (is_available(&calls[i])) {
            shell_print(sh, "%s - %s", calls[i].name, calls[i].help);
        }
    }
    return NULL;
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

/* argv: NAME NUMBER... Calls it and prints errors */
static int call_once(const struct shell *sh, size_t argc, char **argv, const struct fasm_call **call, int32_t *a,
    int32_t *result)
{
    *call = find(sh, argv[0]);
    if (*call == NULL) {
        return -ENOENT;
    }
    if (argc - 1 != (*call)->num_args) {
        shell_print(sh, "error: %s needs %u numbers: %s", (*call)->name, (*call)->num_args, (*call)->help);
        return -EINVAL;
    }
    for (size_t i = 0; i < argc - 1; i++) {
        if (!parse_value(argv[1 + i], &a[i])) {
            shell_print(sh, "error: '%s' is not a number: decimal, or hexadecimal with 0x", argv[1 + i]);
            return -EINVAL;
        }
    }
    *result = calls_dispatch(a[0], a[1], a[2], a[3], a[4], a[5], a[6], (uint32_t)(*call - calls));
    if (*result == -1) {
        shell_print(sh, "error: %s returned -1. %s", (*call)->name, (*call)->help);
        return -EIO;
    }
    return 0;
}

static int cmd_call(const struct shell *sh, size_t argc, char **argv)
{
    const struct fasm_call *call;
    int32_t a[MAX_ARGS] = { 0 }, result;
    int ret = call_once(sh, argc - 1, argv + 1, &call, a, &result);

    if (ret == 0) {
        shell_print(sh, "ok: %s returned %d (0x%x)", call->name, (int)result, (unsigned int)result);
    }
    return ret;
}
SHELL_CMD_ARG_REGISTER(call, NULL, "calls a function of the firmware", cmd_call, 2, MAX_ARGS);

/* Like rule, this is a program written by the firmware. It is called once before, to see whether
 * it works.
 */
static int cmd_input(const struct shell *sh, size_t argc, char **argv)
{
    char source[384], note[64], name[FASM_MAX_VAR + 6];
    struct isa_rule rule = { .name = name, .input = argv[1], .period_ms = INPUT_PERIOD_MS };
    const struct fasm_call *call;
    int32_t a[MAX_ARGS] = { 0 }, result;
    int ret;

    if (strlen(argv[1]) > FASM_MAX_VAR) {
        shell_print(sh, "error: the name '%s' is longer than %d characters", argv[1], FASM_MAX_VAR);
        return -EINVAL;
    }
    ret = call_once(sh, argc - 2, argv + 2, &call, a, &result);
    if (ret != 0) {
        return ret;
    }
    snprintf(name, sizeof(name), "read_%s", argv[1]);
    isa_write_input(source, sizeof(source), &rule, call->name, a, call->num_args);
    snprintf(note, sizeof(note), ": input %s, now %d", argv[1], (int)result);
    return command_load(sh, source, strlen(source), false, note);
}
SHELL_CMD_ARG_REGISTER(input, NULL, "provides an input", cmd_input, 3, MAX_ARGS);
