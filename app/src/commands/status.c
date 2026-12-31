#include "board.h"
#include "clock.h"
#include "commands.h"
#include "devices.h"
#include "functions.h"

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

    for (size_t i = NUM_PINS; i < NUM_PINS + NUM_SENSORS; i++) {
        print_sensor(sh, i);
    }
    shell_print(sh, "uptime: %u s", (unsigned int)(k_uptime_get() / 1000));
    clock_format(time, sizeof(time));
    shell_print(sh, "time: %s", time);
    for (size_t i = 0; i < NUM_PINS; i++) {
        shell_print(sh, "pin %s (GPIO%u): %s", pins[i].name, pins[i].gpio,
            board_pin_is_on(pins[i].gpio) ? "on" : "off");
    }
    if (IS_ENABLED(CONFIG_APP_RULE)) {
        command_print_rules(sh);
    }
    if (IS_ENABLED(CONFIG_APP_FUNCTION)) {
        command_print_functions(sh);
    }
    return 0;
}
#if defined(CONFIG_APP_RULE)
#define HELP "sensors, pins" FUNCTIONS_TEXT(", rules and functions") FUNCTIONS_NONE_TEXT(" and rules")
#else
#define HELP "sensors" FUNCTIONS_TEXT(", pins and functions") FUNCTIONS_NONE_TEXT(" and pins")
#endif
SHELL_CMD_ARG_REGISTER(status, NULL, HELP, cmd_status, 1, 0);
