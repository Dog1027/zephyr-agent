#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "commands.h"
#include "console.h"
#include "runtime.h"

#define BLINK_MS 500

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

static int blink(const struct shell *sh, const struct fasm_pin *pin, const char *time)
{
    struct isa_rule rule = command_rule(pin);
    char source[256], note[MAX_PIN_NAME + 12];
    uint32_t ms;

    if (!command_parse_ms(sh, time, &ms)) {
        return -EINVAL;
    }
    isa_write_blink(source, sizeof(source), &rule);
    snprintf(note, sizeof(note), ": %s toggles", pin->name);
    return command_start(sh, source, strlen(source), ms, note);
}

static int cmd_pin(const struct shell *sh, size_t argc, char **argv)
{
    const struct fasm_pin *pin = command_find_output(sh, argv[1]);
    bool on = strcmp(argv[2], "on") == 0;
    char owner[FASM_MAX_NAME + 1];

    if (pin == NULL) {
        return -EINVAL;
    }
    if (strcmp(argv[2], "blink") == 0) {
        return blink(sh, pin, argc == 4 ? argv[3] : STRINGIFY(BLINK_MS));
    }
    if (argc != 3 || (!on && strcmp(argv[2], "off") != 0)) {
        shell_print(sh, "error: '%s' must be on, off or blink MS", argv[argc - 1]);
        return -EINVAL;
    }
    if (on && !command_confirm_pins(sh, BIT(pin->gpio))) {
        return -ECANCELED;
    }
    if (!runtime_set_pin(pin->gpio, on, owner)) {
        shell_print(sh, "error: the pin is used by %s. If the user wants that, stop it first: stop %s",
            owner, owner);
        return -EBUSY;
    }
    shell_print(sh, "ok: %s is %s", pin->name, on ? "on" : "off");
    return 0;
}
SHELL_CMD_ARG_REGISTER(pin, NULL, "switches a pin", cmd_pin, 3, 1);
