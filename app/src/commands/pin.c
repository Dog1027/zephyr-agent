#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "commands.h"
#include "console.h"
#include "runtime.h"

#define BLINK_MS     500
#define MIN_BLINK_MS 20

const struct fasm_pin *command_find_output(const struct shell *sh, const char *name)
{
    const struct fasm_pin *pin = names_find_pin(name);

    if (pin == NULL) {
        shell_fprintf(sh, SHELL_NORMAL, "error: there is no pin '%s', only", name);
        for (size_t i = 0; i < NUM_PINS; i++) {
            shell_fprintf(sh, SHELL_NORMAL, " %s", pins[i].name);
        }
        shell_print(sh, "");
        return NULL;
    }
    if (pin->input) {
        shell_print(sh, "error: %s is an input and cannot be switched. It is %s now", pin->name,
            board_pin_is_on(pin->gpio) ? "on" : "off");
        return NULL;
    }
    return pin;
}

bool command_confirm_pins(const struct shell *sh, uint32_t mask)
{
    for (size_t i = 0; i < NUM_PINS; i++) {
        if ((mask & BIT(pins[i].gpio)) == 0 || !pins[i].confirm) {
            continue;
        }
        printk("About to use %s (GPIO%u). ", pins[i].name, pins[i].gpio);
        if (!console_confirm("Continue?")) {
            shell_print(sh, "The user refused.");
            return false;
        }
    }
    return true;
}

static int cmd_pin(const struct shell *sh, size_t argc, char **argv)
{
    const struct fasm_pin *pin = command_find_output(sh, argv[1]);
    bool on = strcmp(argv[2], "on") == 0;

    if (pin == NULL) {
        return -EINVAL;
    }
    if (strcmp(argv[2], "blink") == 0) {
        long ms = argc == 4 ? strtol(argv[3], NULL, 10) : BLINK_MS;

        if (ms < MIN_BLINK_MS || ms > 60 * 60 * 1000) {
            shell_print(sh, "error: '%s' must be the milliseconds for blink, at least %d", argv[3], MIN_BLINK_MS);
            return -EINVAL;
        }
        return command_blink(sh, pin, (uint32_t)ms);
    }
    if (strcmp(argv[2], "toggle") == 0) {
        on = !board_pin_is_on(pin->gpio);
    }
    else if (argc != 3 || (!on && strcmp(argv[2], "off") != 0)) {
        shell_print(sh, "error: '%s' must be on, off, toggle or blink MS", argv[argc - 1]);
        return -EINVAL;
    }
    if (on && !command_confirm_pins(sh, BIT(pin->gpio))) {
        return -ECANCELED;
    }
    command_end_blink(pin);
    board_pin_set(pin->gpio, on);
    shell_print(sh, "ok: %s is %s", pin->name, on ? "on" : "off");
    return 0;
}
SHELL_CMD_ARG_REGISTER(pin, NULL, "pin PIN on|off|toggle - switch an output pin once, right now\n"
    "pin PIN blink MS - flash: toggle the pin every MS milliseconds until it is switched again, so blink 500 flashes "
    "once per second. It never ends by itself: for a number of pulses or for microseconds, write a function", cmd_pin, 3, 1);
