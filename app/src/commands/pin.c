#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "commands.h"
#include "console.h"
#include "runtime.h"

#define BLINK_MS 500

const struct fasm_pin *command_find_pin(const struct shell *sh, const char *name)
{
    const struct fasm_pin *pin = names_find_pin(name);

    if (pin == NULL) {
        shell_fprintf(sh, SHELL_NORMAL, "error: there is no pin '%s', only", name);
        for (size_t i = 0; i < NUM_PINS; i++) {
            shell_fprintf(sh, SHELL_NORMAL, " %s", pins[i].name);
        }
        shell_print(sh, "");
    }
    return pin;
}

bool command_confirm_pins(const struct shell *sh, uint32_t mask)
{
    for (size_t i = 0; i < NUM_PINS; i++) {
        if ((mask & BIT(pins[i].gpio)) == 0 || !pins[i].confirm) {
            continue;
        }
        printk("即將使用 %s（GPIO%u）。", pins[i].name, pins[i].gpio);
        if (!console_confirm("要繼續嗎？")) {
            shell_print(sh, "The user refused.");
            return false;
        }
    }
    return true;
}

static int blink(const struct shell *sh, const struct fasm_pin *pin, const char *ms)
{
    struct isa_rule rule = command_rule(pin);
    char source[256], note[MAX_PIN_NAME + 12];
    char *end;

    rule.period_ms = (int)strtol(ms, &end, 10);
    if (end == ms || (*end != '\0' && strcmp(end, "ms") != 0)) {
        shell_print(sh, "error: '%s' must be a number of milliseconds", ms);
        return -EINVAL;
    }
    isa_write_blink(source, sizeof(source), &rule);
    snprintf(note, sizeof(note), ": %s toggles", pin->name);
    return command_load(sh, source, strlen(source), false, note);
}

static int cmd_pin(const struct shell *sh, size_t argc, char **argv)
{
    const struct fasm_pin *pin = command_find_pin(sh, argv[1]);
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
    if (!runtime_set_pin(pin->gpio, on != (pin->safe_level != 0), owner)) {
        shell_print(sh, "error: the pin is used by function %s. If the user wants that, stop it first: kill %s",
            owner, owner);
        return -EBUSY;
    }
    shell_print(sh, "ok: %s is %s", pin->name, on ? "on" : "off");
    return 0;
}
SHELL_CMD_ARG_REGISTER(pin, NULL, "switches a pin", cmd_pin, 3, 1);
