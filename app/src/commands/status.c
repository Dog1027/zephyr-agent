#include "board.h"
#include "clock.h"
#include "commands.h"
#include "inputs.h"
#include "programs.h"
#include "rule_list.h"
#include "runtime.h"

static void print_rule(const struct shell *sh, const struct runtime_info *info)
{
    static const char *const states[] = {
        [RULE_NOT_SAVED] = "",
        [RULE_CHANGED] = " (an older version is saved)",
        [RULE_SAVED] = " (saved)",
    };
    const char *command = rule_list_command(info->name);

    shell_fprintf(sh, SHELL_NORMAL, "active: %s%s", command != NULL ? command : info->name,
        states[rule_list_state(info->name)]);
    if (info->disabled) {
        shell_fprintf(sh, SHELL_NORMAL, ". It was stopped after failures, last code %d", (int)info->last_fail);
    }
    else if (info->waiting) {
        shell_fprintf(sh, SHELL_NORMAL, ". It waits for a value or the time, its pins are off");
    }
    else if (info->fails > 0) {
        shell_fprintf(sh, SHELL_NORMAL, ". %u of %u calls failed, last code %d", (unsigned int)info->fails,
            (unsigned int)info->runs, (int)info->last_fail);
    }
    shell_print(sh, "");
}

void command_print_rules(const struct shell *sh)
{
    struct runtime_info info;
    size_t active = 0;

    for (size_t i = 0; i < RUNTIME_MAX_RULES; i++) {
        if (runtime_get(i, &info)) {
            print_rule(sh, &info);
            active++;
        }
    }
    if (active == 0) {
        shell_print(sh, "no rules are active");
    }
    for (size_t i = 0; i < RUNTIME_MAX_RULES; i++) {
        const char *name = rule_list_name(i);

        if (name != NULL && rule_list_state(name) != RULE_NOT_SAVED && !runtime_find(name, &info)) {
            shell_print(sh, "saved, but not active: %s", rule_list_command(name));
        }
    }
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
    char time[96];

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
            shell_print(sh, "%s: no value, nothing provides it now", var.name);
        }
    }
    shell_print(sh, "uptime: %u s", (unsigned int)(k_uptime_get() / 1000));
    clock_print(time, sizeof(time));
    shell_print(sh, "time: %s", time);
    for (size_t i = 0; i < NUM_PINS; i++) {
        shell_print(sh, "pin %s (GPIO%u): %s", pins[i].name, pins[i].gpio,
            board_pin_is_on(pins[i].gpio) ? "on" : "off");
    }
    command_print_rules(sh);
    print_programs(sh);
    return 0;
}
SHELL_CMD_ARG_REGISTER(status, NULL, "status", cmd_status, 1, 0);
