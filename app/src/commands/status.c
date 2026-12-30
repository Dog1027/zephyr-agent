#include "board.h"
#include "clock.h"
#include "commands.h"
#include "devices.h"
#include "runtime.h"

static void print_sensor(const struct shell *sh, size_t device)
{
    char name[DEVICES_MAX_VALUE_NAME + 1], number[24];
    bool any = false;
    int64_t milli;

    for (int value = devices_next_value(-1); value >= 0; value = devices_next_value(value)) {
        if (devices_of_value(value) != device) {
            continue;
        }
        any = true;
        devices_value_name(value, name, sizeof(name));
        if (devices_read(value, &milli) == 0) {
            devices_format(milli, number, sizeof(number));
            shell_print(sh, "%s: %s %s", name, number, devices_value_unit(value));
        }
        else {
            shell_print(sh, "%s: cannot be read", name);
        }
    }
    if (!any) {
        shell_print(sh, "%s: does not answer", devices_name(device));
    }
}

static int cmd_status(const struct shell *sh, size_t argc, char **argv)
{
    char time[96];

    for (size_t i = NUM_PINS; i < NUM_DEVICES; i++) {
        print_sensor(sh, i);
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
    command_print_rules(sh);
    command_print_functions(sh);
    return 0;
}
SHELL_CMD_ARG_REGISTER(status, NULL, "sensors, pins, rules and functions", cmd_status, 1, 0);
