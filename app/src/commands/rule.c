/* Rules are programs written by the firmware, and run like those of the LLM */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "commands.h"
#include "inputs.h"
#include "isa.h"
#include "runtime.h"

#define PERIOD_MS        100
#define NOTIFY_PERIOD_MS 1000 /* as often as the inputs are read */
#define NOTIFY_PAUSE     60 /* periods; a value that changes around the limit must not flood the user */

/* For pins, or short presses of a button would be missed */
#define PIN_PERIOD_MS    20
#define PIN_PAUSE        3

struct limit {
    const char *input;
    bool above;
    int value;
};

static bool is_pin(const char *name)
{
    for (size_t i = 0; i < NUM_PINS; i++) {
        if (strcmp(name, pins[i].name) == 0) {
            return true;
        }
    }
    return false;
}

/* INPUT -gt N, with the operators of the shell's test command. For pins, also -eq 1 and -eq 0. */
static bool parse_limit(char **argv, struct limit *limit)
{
    const char *op = argv[1];
    bool or_equal = strcmp(op, "-ge") == 0 || strcmp(op, "-le") == 0;
    char *end;

    limit->input = argv[0];
    limit->above = op[0] == '-' && op[1] == 'g';
    limit->value = (int)strtol(argv[2], &end, 10);
    if (strcmp(op, "-eq") == 0 && is_pin(argv[0]) && (limit->value == 0 || limit->value == 1)) {
        limit->above = limit->value == 1; /* > 0 or < 1 */
        limit->value = !limit->value;
        return end != argv[2] && *end == '\0';
    }
    if (or_equal) {
        limit->value += limit->above ? -1 : 1;
    }
    return end != argv[2] && *end == '\0'
        && (or_equal || strcmp(op, "-gt") == 0 || strcmp(op, "-lt") == 0);
}

static bool known_input(const struct shell *sh, const char *name)
{
    struct runtime_var var;

    if (strcmp(name, "time_ms") == 0) {
        return true;
    }
    for (size_t i = 0; i < NUM_INPUTS; i++) {
        if (strcmp(name, inputs[i].name) == 0) {
            return true;
        }
    }
    if (is_pin(name)) {
        return true;
    }
    for (size_t i = 0; i < FASM_MAX_VARS; i++) {
        if (runtime_get_var(i, &var) && strcmp(name, var.name) == 0) {
            return true;
        }
    }
    shell_fprintf(sh, SHELL_NORMAL, "error: there is no input '%s', only time_ms", name);
    for (size_t i = 0; i < NUM_INPUTS; i++) {
        shell_fprintf(sh, SHELL_NORMAL, " %s", inputs[i].name);
    }
    for (size_t i = 0; i < NUM_PINS; i++) {
        shell_fprintf(sh, SHELL_NORMAL, " %s", pins[i].name);
    }
    for (size_t i = 0; i < FASM_MAX_VARS; i++) {
        if (runtime_get_var(i, &var)) {
            shell_fprintf(sh, SHELL_NORMAL, " %s", var.name);
        }
    }
    shell_print(sh, ". Others, for example the value of a sensor, are provided with the command input, or by a program with .out");
    return false;
}

/* argv: on INPUT -gt N off INPUT -lt N */
static int threshold(const struct shell *sh, const struct fasm_pin *pin, size_t argc,
    char **argv)
{
    struct isa_rule rule = command_rule(pin);
    struct limit on, off;
    char source[384], note[128];

    if (argc != 8 || strcmp(argv[0], "on") != 0 || !parse_limit(&argv[1], &on)
        || strcmp(argv[4], "off") != 0 || !parse_limit(&argv[5], &off)
        || strcmp(on.input, off.input) != 0 || on.above == off.above) {
        shell_print(sh, "error: rule needs one limit for on and one for off, of the same input and in "
                        "opposite directions (-gt and -lt), for example: rule %s on temp -gt 45 off "
                        "temp -lt 42. For anything else write a program, see man asm", pin->name);
        return -EINVAL;
    }
    if (!known_input(sh, on.input)) {
        return -EINVAL;
    }
    if (on.above ? off.value > on.value + 1 : off.value < on.value - 1) {
        shell_print(sh, "error: the ranges for on and off overlap. If the pin should be on between two "
                        "limits, rule cannot do it: write a program, see man asm");
        return -EINVAL;
    }

    rule.input = on.input;
    rule.above = on.above;
    rule.on_value = on.value;
    rule.off_value = off.value;
    isa_write_threshold(source, sizeof(source), &rule);
    /* What the rule really does, in case the LLM tells the user something else */
    snprintf(note, sizeof(note), ": %s on when %s %c %d, off when %s %c %d", pin->name, on.input,
        on.above ? '>' : '<', rule.on_value, on.input, on.above ? '<' : '>', rule.off_value);
    return command_start(sh, source, strlen(source), is_pin(on.input) ? PIN_PERIOD_MS : PERIOD_MS, note);
}

struct isa_rule command_rule(const struct fasm_pin *pin)
{
    static char name[MAX_PIN_NAME + 6];

    snprintf(name, sizeof(name), "%s_rule", pin->name);
    return (struct isa_rule){
        .name = name,
        .pin = pin->name,
    };
}

static int cmd_rule(const struct shell *sh, size_t argc, char **argv)
{
    const struct fasm_pin *pin = command_find_output(sh, argv[1]);

    return pin != NULL ? threshold(sh, pin, argc - 2, argv + 2) : -EINVAL;
}
SHELL_CMD_ARG_REGISTER(rule, NULL, "switches a pin at limits", cmd_rule, 3, 7);

/* The name says what it is about, because the user sees it in the notification */
static int cmd_notify(const struct shell *sh, size_t argc, char **argv)
{
    struct isa_rule rule = { 0 };
    char source[384], note[96], name[FASM_MAX_NAME + 1];
    struct limit limit;

    if (!parse_limit(&argv[1], &limit)) {
        shell_print(sh, "error: notify needs one limit, for example: notify temp -gt 45. For anything "
                        "else write a program that uses call notify, see man asm");
        return -EINVAL;
    }
    if (!known_input(sh, limit.input)) {
        return -EINVAL;
    }
    snprintf(name, sizeof(name), "%s_%s_%s%d", limit.input, limit.above ? "gt" : "lt",
        limit.value < 0 ? "minus_" : "", abs(limit.value));
    rule.name = name;
    rule.input = limit.input;
    rule.above = limit.above;
    rule.on_value = limit.value;
    isa_write_notify(source, sizeof(source), &rule, is_pin(limit.input) ? PIN_PAUSE : NOTIFY_PAUSE);
    snprintf(note, sizeof(note), ": it tells the user when %s %c %d", limit.input, limit.above ? '>' : '<',
        limit.value);
    return command_start(sh, source, strlen(source), is_pin(limit.input) ? PIN_PERIOD_MS : NOTIFY_PERIOD_MS, note);
}
SHELL_CMD_ARG_REGISTER(notify, NULL, "tells the user about a limit", cmd_notify, 4, 0);
