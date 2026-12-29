/* Rules are programs written by the firmware, so they run like any other function */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "commands.h"
#include "inputs.h"
#include "isa.h"

#define THRESHOLD_MS 100
#define BLINK_MS     500

struct limit {
    char input[16];
    bool above;
    long value;
};

/* "temp>45", also with >= or <=. Returns what follows, or NULL. */
static const char *parse_limit(const char *s, struct limit *limit)
{
    size_t n = strcspn(s, "<>=");
    bool or_equal;
    char *end;

    if (n == 0 || n >= sizeof(limit->input) || (s[n] != '<' && s[n] != '>')) {
        return NULL;
    }
    memcpy(limit->input, s, n);
    limit->input[n] = '\0';
    limit->above = s[n] == '>';
    or_equal = s[n + 1] == '=';
    s += n + 1 + or_equal;
    limit->value = strtol(s, &end, 10);
    if (or_equal) {
        limit->value += limit->above ? -1 : 1;
    }
    return end == s ? NULL : end;
}

static bool known_input(const struct shell *sh, const char *name)
{
    if (strcmp(name, "time_ms") == 0) {
        return true;
    }
    for (size_t i = 0; i < NUM_INPUTS; i++) {
        if (strcmp(name, inputs[i].name) == 0) {
            return true;
        }
    }
    shell_fprintf(sh, SHELL_NORMAL, "error: there is no input '%s', only time_ms", name);
    for (size_t i = 0; i < NUM_INPUTS; i++) {
        shell_fprintf(sh, SHELL_NORMAL, " %s", inputs[i].name);
    }
    shell_print(sh, "");
    return false;
}

static int blink(const struct shell *sh, const struct fasm_pin *pin, struct isa_rule *rule, const char *ms)
{
    char source[256], note[MAX_PIN_NAME + 12];
    char *end;

    rule->period_ms = (int)strtol(ms, &end, 10);
    if (end == ms || (*end != '\0' && strcmp(end, "ms") != 0)) {
        shell_print(sh, "error: '%s' must be a number of milliseconds", ms);
        return -EINVAL;
    }
    isa_write_blink(source, sizeof(source), rule);
    snprintf(note, sizeof(note), ": %s toggles", pin->name);
    return command_load(sh, source, strlen(source), false, note);
}

static int threshold(const struct shell *sh, const struct fasm_pin *pin, struct isa_rule *rule,
    const char *text)
{
    struct limit on, off;
    char source[384], note[128];
    const char *s = strncmp(text, "on", 2) == 0 ? parse_limit(text + 2, &on) : NULL;

    s = s != NULL && strncmp(s, "off", 3) == 0 ? parse_limit(s + 3, &off) : NULL;
    if (s == NULL || *s != '\0' || strcmp(on.input, off.input) != 0 || on.above == off.above) {
        shell_print(sh, "error: '%s' must be one limit for on and one for off, of the same input and "
                        "in opposite directions, for example: rule %s on temp>45 off temp<42. For "
                        "anything else write a function, see help asm", text, pin->name);
        return -EINVAL;
    }
    if (!known_input(sh, on.input)) {
        return -EINVAL;
    }
    if (on.above ? off.value > on.value + 1 : off.value < on.value - 1) {
        shell_print(sh, "error: the ranges for on and off overlap. If the pin should be on between two "
                        "limits, rule cannot do it: write a function, see help asm");
        return -EINVAL;
    }

    rule->period_ms = THRESHOLD_MS;
    rule->input = on.input;
    rule->above = on.above;
    rule->on_value = (int)on.value;
    rule->off_value = (int)off.value;
    isa_write_threshold(source, sizeof(source), rule);
    /* What the rule really does, in case the LLM tells the user something else */
    snprintf(note, sizeof(note), ": %s on when %s %c %d, off when %s %c %d", pin->name, on.input,
        on.above ? '>' : '<', rule->on_value, on.input, on.above ? '<' : '>', rule->off_value);
    return command_load(sh, source, strlen(source), false, note);
}

static int cmd_rule(const struct shell *sh, size_t argc, char **argv)
{
    const struct fasm_pin *pin = command_find_pin(sh, argv[1]);
    char name[MAX_PIN_NAME + 6];
    struct isa_rule rule = { .name = name };
    char text[80] = "";

    if (pin == NULL) {
        return -EINVAL;
    }
    /* Only one function can use a pin, so its name is enough. A new rule replaces the old one. */
    snprintf(name, sizeof(name), "%s_rule", pin->name);
    rule.on_reg = pin->safe_level ? "GPIO_OUT_W1TC" : "GPIO_OUT_W1TS";
    rule.off_reg = pin->safe_level ? "GPIO_OUT_W1TS" : "GPIO_OUT_W1TC";
    rule.mask = BIT(pin->gpio);

    if (strcmp(argv[2], "blink") == 0 && argc <= 4) {
        return blink(sh, pin, &rule, argc == 4 ? argv[3] : STRINGIFY(BLINK_MS));
    }
    /* Spaces make no difference: "on temp > 45" */
    for (size_t i = 2; i < argc; i++) {
        strncat(text, argv[i], sizeof(text) - 1 - strlen(text));
    }
    return threshold(sh, pin, &rule, text);
}
SHELL_CMD_ARG_REGISTER(rule, NULL, "switches a pin at limits, or blinks", cmd_rule, 3, 8);
