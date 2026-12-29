/* What runs again and again: start and stop, and input. See rule.c and pin.c for the others. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "boot_list.h"
#include "commands.h"
#include "console.h"
#include "isa.h"
#include "programs.h"
#include "runtime.h"

#define INPUT_PERIOD_MS 1000

/* For the boot list */
static struct {
    char name[FASM_MAX_NAME + 1];
    char command[COMMAND_MAX_BOOT + 1]; /* empty if it was longer */
} started[RUNTIME_MAX_JOBS];

const char *command_of_job(const char *name)
{
    struct runtime_info job;

    for (size_t i = 0; i < ARRAY_SIZE(started); i++) {
        if (strcmp(started[i].name, name) == 0 && runtime_find(name, &job) && started[i].command[0] != '\0') {
            return started[i].command;
        }
    }
    return NULL;
}

/* Every job has a place: those of stopped ones are free */
static void remember_command(const char *name, const char *command)
{
    struct runtime_info job;
    size_t place = 0;

    for (size_t i = 0; i < ARRAY_SIZE(started); i++) {
        if (strcmp(started[i].name, name) == 0) {
            place = i;
            break;
        }
        if (!runtime_find(started[i].name, &job)) {
            place = i;
        }
    }
    command += strspn(command, " \t");
    strncpy(started[place].name, name, sizeof(started[place].name) - 1);
    snprintf(started[place].command, sizeof(started[place].command), "%s",
        strlen(command) <= COMMAND_MAX_BOOT ? command : "");
}

int command_start(const struct shell *sh, const char *source, size_t len, uint32_t period_ms, const char *note)
{
    struct fasm *as = &command_fasm;
    enum runtime_err err;

    if (period_ms < FASM_PERIOD_STEP || period_ms > FASM_PERIOD_MAX || period_ms % FASM_PERIOD_STEP != 0) {
        shell_print(sh, "error: the time must be a multiple of %d ms, up to %d", FASM_PERIOD_STEP, FASM_PERIOD_MAX);
        return -EINVAL;
    }
    err = runtime_check(source, len, as);
    if (err == RUNTIME_OK) {
        if (!command_confirm_pins(sh, as->gpio_used)) {
            return -ECANCELED;
        }
        err = runtime_start(source, len, period_ms, as);
    }
    if (err != RUNTIME_OK) {
        return command_print_error(sh, err, source, len);
    }
    remember_command(as->name, command_input.line);
    shell_print(sh, "ok: %s is running every %u ms%s", as->name, (unsigned int)period_ms, note);
    if (!console_is_unattended()) {
        /* LLMs forget this part of a request once it is running */
        shell_print(sh, "It ends when the board restarts. Only if the user asked for more, now call: boot add %s",
            as->name);
    }
    return 0;
}

bool command_parse_ms(const struct shell *sh, const char *s, uint32_t *ms)
{
    char *end;
    unsigned long value = strtoul(s, &end, 10);

    if (*s < '0' || *s > '9' || (*end != '\0' && strcmp(end, "ms") != 0) || value > UINT32_MAX) {
        shell_print(sh, "error: '%s' must be a number of milliseconds", s);
        return false;
    }
    *ms = (uint32_t)value;
    return true;
}

static int cmd_start(const struct shell *sh, size_t argc, char **argv)
{
    size_t len;
    const char *source = programs_source(argv[1], &len);
    uint32_t ms;

    if (source == NULL) {
        return command_no_program(sh, argv[1]);
    }
    return command_parse_ms(sh, argv[2], &ms) ? command_start(sh, source, len, ms, "") : -EINVAL;
}
SHELL_CMD_ARG_REGISTER(start, NULL, "runs a program again and again", cmd_start, 3, 0);

static int cmd_stop(const struct shell *sh, size_t argc, char **argv)
{
    struct runtime_info job;
    size_t n = 0;

    if (runtime_stop(argv[1]) == RUNTIME_OK) {
        shell_print(sh, "ok: %s is stopped, its pins are off", argv[1]);
        if (boot_list()[0] != '\0') {
            shell_print(sh, "At every boot, these commands still run. If one of them starts it, ask the user whether "
                            "to remove it with boot rm:");
            command_print_boot_list(sh);
        }
        return 0;
    }
    shell_fprintf(sh, SHELL_NORMAL, "error: '%s' is not running", argv[1]);
    for (size_t i = 0; i < RUNTIME_MAX_JOBS; i++) {
        if (runtime_get(i, &job)) {
            shell_fprintf(sh, SHELL_NORMAL, "%s %s", n++ == 0 ? ", only:" : "", job.name);
        }
    }
    shell_print(sh, "");
    return -ENOENT;
}
SHELL_CMD_ARG_REGISTER(stop, NULL, "stops what runs again and again", cmd_stop, 2, 0);

/* Like rule, this is a program written by the firmware. The function is called once before, to see
 * whether it works; not at boot, where the device may not be ready yet.
 */
static int cmd_input(const struct shell *sh, size_t argc, char **argv)
{
    char source[384], note[64], name[FASM_MAX_VAR + 6];
    struct isa_rule rule = { .name = name, .input = argv[1] };
    const struct fasm_call *call;
    int32_t a[COMMAND_MAX_ARGS] = { 0 }, result = 0;
    bool unattended = console_is_unattended();
    int ret;

    if (strlen(argv[1]) > FASM_MAX_VAR) {
        shell_print(sh, "error: the name '%s' is longer than %d characters", argv[1], FASM_MAX_VAR);
        return -EINVAL;
    }
    ret = command_call(sh, argc - 2, argv + 2, &call, a, unattended ? NULL : &result);
    if (ret != 0) {
        return ret;
    }
    snprintf(name, sizeof(name), "read_%s", argv[1]);
    isa_write_input(source, sizeof(source), &rule, call->name, a, call->num_args);
    if (unattended) {
        snprintf(note, sizeof(note), ": input %s", argv[1]);
    }
    else {
        snprintf(note, sizeof(note), ": input %s, now %d", argv[1], (int)result);
    }
    return command_start(sh, source, strlen(source), INPUT_PERIOD_MS, note);
}
SHELL_CMD_ARG_REGISTER(input, NULL, "provides an input", cmd_input, 3, COMMAND_MAX_ARGS);
