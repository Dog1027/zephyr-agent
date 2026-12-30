#include "board.h"
#include "clock.h"
#include "commands.h"
#include "inputs.h"
#include "runtime.h"

static int cmd_status(const struct shell *sh, size_t argc, char **argv)
{
    char time[96];

    inputs_read(UINT32_MAX);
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
    clock_format(time, sizeof(time));
    shell_print(sh, "time: %s", time);
    for (size_t i = 0; i < NUM_PINS; i++) {
        shell_print(sh, "pin %s (GPIO%u): %s", pins[i].name, pins[i].gpio,
            board_pin_is_on(pins[i].gpio) ? "on" : "off");
    }
    command_print_rules(sh, false);
    command_print_functions(sh);
    return 0;
}
SHELL_CMD_ARG_REGISTER(status, NULL, "inputs, pins, rules and functions", cmd_status, 1, 0);
