#include "board.h"
#include "boot_list.h"
#include "commands.h"
#include "inputs.h"
#include "programs.h"
#include "runtime.h"

static void print_job(const struct shell *sh, const struct runtime_info *info)
{
    shell_fprintf(sh, SHELL_NORMAL, "%s %s: every %u ms, %u runs, %u failures",
        info->disabled ? "stopped after failures:" : info->waiting ? "waiting for a shared value, pins off:" : "running",
        info->name, (unsigned int)info->period_ms, (unsigned int)info->runs, (unsigned int)info->fails);
    if (info->last_fail != 0) {
        shell_fprintf(sh, SHELL_NORMAL, ", last failure code %d", (int)info->last_fail);
    }
    shell_print(sh, "");
}

static void print_programs(const struct shell *sh)
{
    static const char *const states[] = {
        [PROGRAM_LOADED] = "not saved",
        [PROGRAM_CHANGED] = "an older version is saved",
        [PROGRAM_SAVED] = "saved",
    };

    for (size_t i = 0; programs_name(i) != NULL; i++) {
        shell_print(sh, "program %s: %s", programs_name(i), states[programs_state(programs_name(i))]);
    }
}

static int cmd_status(const struct shell *sh, size_t argc, char **argv)
{
    struct runtime_info info;
    size_t jobs = 0;

    for (size_t i = 0; i < NUM_INPUTS; i++) {
        int32_t value;

        if (inputs_get(i, &value)) {
            shell_print(sh, "%s: %d %s", inputs[i].name, (int)value, inputs[i].unit);
        }
        else {
            shell_print(sh, "%s: cannot be read", inputs[i].name);
        }
    }
    for (size_t i = 0; i < FASM_MAX_VARS; i++) {
        struct runtime_var var;

        if (!runtime_get_var(i, &var)) {
            continue;
        }
        if (var.valid) {
            shell_print(sh, "%s: %d (from %s)", var.name, (int)var.value, var.writer);
        }
        else if (var.writer[0] != '\0') {
            shell_print(sh, "%s: no value yet (from %s)", var.name, var.writer);
        }
        else {
            shell_print(sh, "%s: no value, nothing provides it", var.name);
        }
    }
    shell_print(sh, "uptime: %u s", (unsigned int)(k_uptime_get() / 1000));
    for (size_t i = 0; i < NUM_PINS; i++) {
        shell_print(sh, "pin %s (GPIO%u): %s", pins[i].name, pins[i].gpio,
            board_pin_is_on(pins[i].gpio) ? "on" : "off");
    }
    for (size_t i = 0; i < RUNTIME_MAX_JOBS; i++) {
        if (runtime_get(i, &info)) {
            print_job(sh, &info);
            jobs++;
        }
    }
    if (jobs == 0) {
        shell_print(sh, "nothing is running");
    }
    print_programs(sh);
    if (boot_list()[0] != '\0') {
        shell_print(sh, "at every boot:");
        command_print_boot_list(sh);
    }
    return 0;
}
SHELL_CMD_ARG_REGISTER(status, NULL, "status", cmd_status, 1, 0);
