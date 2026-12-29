#include "board.h"
#include "commands.h"
#include "inputs.h"
#include "runtime.h"
#include "saved.h"

static void print_function(const struct shell *sh, const struct runtime_info *info)
{
    shell_fprintf(sh, SHELL_NORMAL, "function %s: %s, every %u ms, %u runs, %u failures", info->name,
        info->disabled ? "disabled after failures"
            : info->waiting ? "waiting for a shared value, pins off" : "running", (unsigned int)info->period_ms,
        (unsigned int)info->runs, (unsigned int)info->fails);
    if (info->last_fail != 0) {
        shell_fprintf(sh, SHELL_NORMAL, ", last failure code %d", (int)info->last_fail);
    }
    switch (saved_state(info->name)) {
    case SAVED_YES:
        shell_fprintf(sh, SHELL_NORMAL, ", saved");
        break;
    case SAVED_OLDER:
        shell_fprintf(sh, SHELL_NORMAL, ", an older version is saved");
        break;
    default:
        break;
    }
    shell_print(sh, "");
}

static int cmd_status(const struct shell *sh, size_t argc, char **argv)
{
    struct runtime_info info;
    size_t functions = 0;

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
            shell_print(sh, "%s: no value, no function writes it", var.name);
        }
    }
    shell_print(sh, "uptime: %u s", (unsigned int)(k_uptime_get() / 1000));
    for (size_t i = 0; i < NUM_PINS; i++) {
        shell_print(sh, "pin %s (GPIO%u): %s", pins[i].name, pins[i].gpio,
            board_pin_is_on(pins[i].gpio) ? "on" : "off");
    }
    for (size_t i = 0; i < RUNTIME_MAX_FUNCS; i++) {
        if (runtime_get(i, &info)) {
            print_function(sh, &info);
            functions++;
        }
    }
    if (functions == 0) {
        shell_print(sh, "no functions loaded");
    }
    for (size_t i = 0; i < RUNTIME_MAX_FUNCS; i++) {
        const char *name = saved_name(i);

        if (name != NULL && !runtime_find(name, &info)) {
            shell_print(sh, "saved function %s: not loaded", name);
        }
    }
    return 0;
}
SHELL_CMD_ARG_REGISTER(status, NULL, "status", cmd_status, 1, 0);
