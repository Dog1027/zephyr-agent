/* What goes on without the LLM: rule and input, which is a rule as well. See rule.h for the language. */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "commands.h"
#include "console.h"
#include "function_list.h"
#include "isa.h"
#include "rule.h"
#include "rule_list.h"
#include "runtime.h"

#define INPUT_PERIOD_MS 1000

#define CREATE "rule create "
#define TEST   "rule test "
/* So that a test can also become a saved rule */
#define MAX_LINE (RULE_LIST_MAX_COMMAND - (int)(sizeof(CREATE) - sizeof(TEST)))

static bool is_word(const char *s, const char *const *words)
{
    while (*words != NULL && strcmp(s, *words) != 0) {
        words++;
    }
    return *words != NULL;
}

int command_check_name(const struct shell *sh, const char *name)
{
    static const char *const reserved[] = { "when", "if", "every", "after", "at", "create", "add", "test", "rm", "list",
        "NAME", NULL };

    if (is_word(name, reserved)) {
        shell_print(sh, "error: the name is missing before '%s', for example rule create night when ...", name);
        return -EINVAL;
    }
    for (const char *c = name; *c != '\0'; c++) {
        if (!(*c >= 'a' && *c <= 'z') && !(*c >= 'A' && *c <= 'Z') && !(*c >= '0' && *c <= '9') && *c != '_'
            && *c != '-') {
            shell_print(sh, "error: the name '%s' may only have letters, digits, _ and -", name);
            return -EINVAL;
        }
    }
    if (name[0] == '\0' || strlen(name) > FASM_MAX_NAME) {
        shell_print(sh, "error: the name must have 1 to %d characters", FASM_MAX_NAME);
        return -EINVAL;
    }
    return 0;
}

/* The source of what a call action names: a loaded function, or one that calls a built-in one with its numbers */
static int find_source(const struct shell *sh, const struct rule_call *call, char *buf, size_t cap,
    struct runtime_source *source)
{
    const struct fasm_builtin *builtin;
    int ret;

    source->s = function_list_source(call->name, &source->len);
    if (source->s != NULL) {
        if (call->num_args > 0) {
            shell_print(sh, "error: in a rule, a function is called without numbers");
            return -EINVAL;
        }
        return 0;
    }
    ret = command_find_builtin(sh, call->name, call->num_args, &builtin);
    if (ret != 0) {
        return ret;
    }
    isa_write_call(buf, cap, call->name, NULL, builtin->name, call->args, call->num_args);
    source->s = buf;
    source->len = strlen(buf);
    return 0;
}

/* What the LLM often forgets. Not at boot. */
static void print_hints(const struct shell *sh, const char *name, uint32_t gpio_used)
{
    struct runtime_info info, other;

    if (console_is_unattended() || !runtime_find_rule(name, &info)) {
        return;
    }
    for (size_t i = 0; i < RUNTIME_MAX_RULES; i++) {
        if (runtime_get_rule(i, &other) && strcmp(other.name, name) != 0 && (other.gpio_used & gpio_used) != 0) {
            shell_print(sh, "Rule %s switches the same pin, and the last action counts. If they disturb each other, "
                "make a single rule for all cases, rule create NAME when ... do ... else when ... do ... else "
                            "..., and delete the others with rule rm", other.name);
            break;
        }
    }
}

/* --- Saving --- */

/* With everything that a running rule needs: the functions that it calls, and the rules that provide its values. Does
 * not write what is already saved.
 */
static int save_rule(const char *name, const char *command)
{
    char line[RULE_LIST_MAX_COMMAND + 2];
    struct runtime_info info = { 0 }, provider;
    struct runtime_var var;
    int ret;

    runtime_find_rule(name, &info);
    if (strncmp(command, TEST, strlen(TEST)) == 0) { /* one that a saved rule needs */
        snprintf(line, sizeof(line), CREATE "%s", command + strlen(TEST));
        command = line;
    }
    ret = rule_list_add(name, command, true, info.once);
    for (size_t i = 0; ret == 0 && function_list_name(i) != NULL; i++) {
        if (rule_list_has_call(command, function_list_name(i)) && function_list_state(function_list_name(i)) != FUNCTION_SAVED) {
            ret = function_list_save(function_list_name(i));
        }
    }
    for (size_t i = 0; ret == 0 && i < FASM_MAX_VARS; i++) {
        if ((info.vars_in & BIT(i)) != 0 && runtime_get_var(i, &var) && runtime_find_rule(var.writer, &provider)
            && rule_list_command(var.writer) != NULL && rule_list_command(var.writer) != rule_list_saved_command(var.writer)) {
            snprintf(line, sizeof(line), "%s", rule_list_command(var.writer));
            ret = save_rule(var.writer, line);
        }
    }
    return ret;
}

/* Starts it, and keeps the command if save. Returns like a command. */
static int start(const struct shell *sh, const char *name, const char *line, bool save, struct rule *rule,
    const struct runtime_source *sources, size_t num, const char *note)
{
    uint32_t gpio_used = rule->gpio_used;
    enum runtime_err err;
    size_t failed = 0;
    int ret;

    if (strlen(line) > MAX_LINE) {
        shell_print(sh, "error: the rule is too long, all of it may have %d bytes", MAX_LINE);
        return -E2BIG;
    }
    if (!rule_list_has_room(name, save)) {
        return command_print_error(sh, RUNTIME_E_FULL, "", 0);
    }
    for (size_t i = 0; i < num; i++) {
        err = runtime_check_function(sources[i].s, sources[i].len, &command_fasm);
        if (err != RUNTIME_OK) {
            return command_print_error(sh, err, sources[i].s, sources[i].len);
        }
        gpio_used |= command_fasm.gpio_used;
    }
    if (!command_confirm_pins(sh, gpio_used)) {
        return -ECANCELED;
    }
    err = runtime_start_rule(name, rule, sources, num, &command_fasm, &failed);
    if (err != RUNTIME_OK) {
        return command_print_error(sh, err, sources[failed].s, sources[failed].len);
    }
    if (save && rule->kind == RULE_AFTER) { /* nobody knows how much time is left after a restart */
        rule_list_remove(name);
    }
    ret = save && rule->kind != RULE_AFTER ? save_rule(name, line) : rule_list_add(name, line, false, false);
    shell_fprintf(sh, SHELL_NORMAL, "ok: %s is %s", name,
        rule->kind == RULE_AFTER || rule->once ? "waiting for its time" : "active");
    if (ret != 0) {
        shell_print(sh, "%s. But it cannot be saved (%d), so it is gone after a restart", note, ret);
    }
    else if (!save) {
        shell_print(sh, " as a test, gone after a restart. Only if the user wants to keep it: " CREATE "%s with the "
            "same text", name);
    }
    else {
        shell_print(sh, "%s%s", rule->kind == RULE_AFTER ? "" : ", also after a restart", note);
    }
    print_hints(sh, name, gpio_used);
    return 0;
}

/* The first word, or all words before when, every and so on: "light on after 5 ..." gets the name
 * light_on. Returns the text after the name.
 */
static const char *parse_name(const char *text, char *name, size_t cap)
{
    static const char *const kinds[] = { "when", "if", "every", "at", "after", NULL };
    const char *after_first = NULL;
    size_t first = 0, n = 0;

    for (int words = 0; words < 5; words++) {
        size_t len = strcspn(text, " ");
        char word[FASM_MAX_NAME + 1];

        snprintf(word, sizeof(word), "%.*s", (int)len, text);
        if (words > 0 && is_word(word, kinds)) {
            return text;
        }
        if (len == 0) {
            break;
        }
        for (size_t i = 0; i <= len && n < cap - 1; i++) {
            char c = i > 0 ? text[i - 1] : '_';

            if (c != '"' && c != '\'' && (i > 0 || words > 0)) {
                name[n++] = c;
            }
        }
        name[n] = '\0';
        text += len;
        text += strspn(text, " ");
        if (words == 0) {
            after_first = text;
            first = n;
        }
    }
    name[first] = '\0';
    return after_first != NULL ? after_first : text;
}

/* text: NAME when ... do ... */
static int make_rule(const struct shell *sh, const char *text, bool save)
{
    static char line[CONFIG_SHELL_CMD_BUFF_SIZE + sizeof(CREATE)];
    char name[FASM_MAX_NAME + 2]; /* one more, to see that it is too long */
    static struct rule rule;
    static struct rule_calls calls;
    static char generated[RULE_MAX_CALLS][256];
    struct runtime_source sources[RULE_MAX_CALLS] = { 0 };
    char error[256];
    int ret;

    text = parse_name(text, name, sizeof(name));
    ret = command_check_name(sh, name);
    if (ret != 0) {
        return ret;
    }
    if (!rule_parse(&rule, &calls, text, error, sizeof(error))) {
        shell_print(sh, "error: %s", error);
        return -EINVAL;
    }
    for (size_t i = 0; i < calls.num; i++) {
        ret = find_source(sh, &calls.call[i], generated[i], sizeof(generated[i]), &sources[i]);
        if (ret != 0) {
            return ret;
        }
    }
    snprintf(line, sizeof(line), "%s%s %s", save ? CREATE : TEST, name, text);
    return start(sh, name, line, save, &rule, sources, calls.num, "");
}

static void print_names(const struct shell *sh)
{
    for (size_t i = 0; i < RULE_LIST_MAX; i++) {
        if (rule_list_name(i) != NULL) {
            shell_fprintf(sh, SHELL_NORMAL, " %s", rule_list_name(i));
        }
    }
    shell_print(sh, "");
}

/* Also the saved one, except if it is hidden by a test: then this only ends the test */
static int remove_rule(const struct shell *sh, const char *text)
{
    const char *saved;
    char name[FASM_MAX_NAME + 1];
    bool active, was_test;
    int ret;

    snprintf(name, sizeof(name), "%.*s", (int)sizeof(name) - 1, text);
    for (size_t n = strlen(name); n > 0 && name[n - 1] == ' '; n--) {
        name[n - 1] = '\0';
    }
    for (char *c = name; *c != '\0'; c++) { /* as in parse_name() */
        *c = *c == ' ' ? '_' : *c;
    }
    saved = rule_list_saved_command(name);
    was_test = saved != NULL && rule_list_command(name) != saved;
    active = runtime_stop_rule(name) == RUNTIME_OK;
    if (was_test && active) {
        rule_list_remove_unsaved(name);
        shell_print(sh, "ok: the test is over, now the rule from before is back:");
        if (strncmp(saved, CREATE, strlen(CREATE)) != 0) { /* from input */
            shell_print(sh, "after a restart: %s", saved);
            return 0;
        }
        return make_rule(sh, saved + strlen(CREATE), true);
    }
    ret = rule_list_remove(name);
    if (ret != 0 && ret != -ENOENT) {
        shell_print(sh, "error: cannot write to the flash, so %s may be there again after a restart", name);
        return -EIO;
    }
    if (active || ret == 0) {
        shell_print(sh, "ok: rule %s is deleted, its pins are off", name);
        return 0;
    }
    if (function_list_state(name) != FUNCTION_NONE) {
        shell_print(sh, "error: %s is a function, not a rule. To delete it: function rm %s", name, name);
        return -ENOENT;
    }
    shell_fprintf(sh, SHELL_NORMAL, "error: there is no rule '%s', only", name);
    print_names(sh);
    return -ENOENT;
}

/* The text after word if text starts with it, otherwise NULL */
static const char *after_word(const char *text, const char *word)
{
    size_t len = strlen(word);

    if (strncmp(text, word, len) != 0 || (text[len] != ' ' && text[len] != '\0')) {
        return NULL;
    }
    return text + len + strspn(text + len, " ");
}

static void print_rule(const struct shell *sh, const struct runtime_info *info)
{
    const char *command = rule_list_command(info->name), *saved = rule_list_saved_command(info->name);

    shell_fprintf(sh, SHELL_NORMAL, "active: %s", command != NULL ? command : info->name);
    if (command != saved) {
        shell_fprintf(sh, SHELL_NORMAL, saved != NULL ? " (after a restart again: %s)" : " (gone after a "
            "restart)", saved);
    }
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
        if (runtime_get_rule(i, &info)) {
            print_rule(sh, &info);
            active++;
        }
    }
    if (active == 0) {
        shell_print(sh, "no rules are active");
    }
    for (size_t i = 0; i < RULE_LIST_MAX; i++) {
        const char *name = rule_list_name(i);

        if (name != NULL && !runtime_find_rule(name, &info)) {
            shell_print(sh, "saved, but not active: %s", rule_list_saved_command(name));
        }
    }
}

static const char rules[] =
    "CONDITION: INPUT -gt|-ge|-lt|-le|-eq|-ne NUMBER, or PIN on|off, joined with and / or. INPUT is temp, a pin, a "
    "value of input, or clock: rule create night when clock -ge 22:00 or clock -lt 06:00 do pin led on else pin led "
    "off. After it, for SECONDS: it must be true for so long.\n"
    "ACTIONS, separated by ;: pin PIN on|off|toggle / pin PIN blink MS / sleep SECONDS / notify TEXT (tells the user) "
    "/ call FUNCTION / call FUNCTION NUMBER...\n"
    "SECONDS can also be 500ms, 10m or 2h. At fixed times: rule create bell at 08:00,12:30 mon-fri do ACTIONS\n"
    "They run once each time CONDITION gets true, not again and again while it is. Without else, they are finished "
    "even if it is no longer true, and start again when it gets true again.\n"
    "Several cases, the first true one counts: rule create heat when temp -gt 60 do pin led on else when temp -gt 45 "
    "do pin led blink 200 else pin led off\n"
    "Another limit for the way back: rule create cool when temp -gt 40 for 10 do pin led on until temp -lt 35 for 5 "
    "do pin led off\n"
    "On and off with a button: rule create lamp when button on do pin led toggle\n"
    "Several rules may use the same pin: the last action counts. rule create with the same NAME replaces a rule.";

/* argv[1] is the first word of the name, argv[2] all the text after it as it was written */
static const char *name_and_rest(size_t argc, char **argv)
{
    static char text[CONFIG_SHELL_CMD_BUFF_SIZE];

    snprintf(text, sizeof(text), "%s %s", argv[1], argc > 2 ? argv[2] : "");
    return text;
}

static int cmd_create(const struct shell *sh, size_t argc, char **argv)
{
    return make_rule(sh, name_and_rest(argc, argv), strcmp(argv[0], "test") != 0);
}

static int cmd_rm(const struct shell *sh, size_t argc, char **argv)
{
    return remove_rule(sh, name_and_rest(argc, argv));
}

static int cmd_list(const struct shell *sh, size_t argc, char **argv)
{
    command_print_rules(sh);
    return 0;
}

static int cmd_manual(const struct shell *sh, size_t argc, char **argv)
{
    shell_print(sh, "%s", rules);
    return SHELL_CMD_HELP_PRINTED;
}

/* What does not start with one of the subcommands is taken as create: LLMs may leave it out, and
 * older versions saved rules like this.
 */
static int cmd_rule(const struct shell *sh, size_t argc, char **argv)
{
    const char *text = after_word(command_input.line, "rule");
    const char *rest;

    if (text == NULL || *text == '\0') {
        shell_help(sh);
        return SHELL_CMD_HELP_PRINTED;
    }
    rest = after_word(text, "add");
    return make_rule(sh, rest != NULL ? rest : text, true);
}

SHELL_STATIC_SUBCMD_SET_CREATE(rule_commands,
    /* 2: the command itself and the first word. The rest is not split. */
    SHELL_CMD_ARG(create, NULL,
        "rule create NAME when CONDITION [for SECONDS] do ACTIONS [else ACTIONS] - from now on, each time CONDITION "
        "gets true. ACTIONS are pin PIN on|off|toggle, pin PIN blink MS, sleep SECONDS, notify TEXT (a message to the "
        "user) and call, separated by ;. Examples: rule create fan when temp -gt 40 and button off for 10 do pin led "
        "on else pin led off. With another limit for off: rule create warm when temp -gt 45 do pin led on else when "
        "temp -lt 42 do pin led off. From one time to another: rule create night when clock -ge 22:00 or clock -lt "
        "06:00 do pin led on else pin led off. for means: only after CONDITION was true for so long. To switch "
        "something on for some time, use sleep: rule create door when button on do pin led on; sleep 5; pin led off\n"
        "rule create NAME every SECONDS do ACTIONS - from now on, again and again, for example: rule create flash "
        "every 10 do pin led on; sleep 2; pin led off\n"
        "rule create NAME at HH:MM [once|DAYS] do ACTIONS - at a time of the day. Every day, only once, or on some "
        "days, for example: rule create water at 07:00 mon,wed,fri do pin led on; sleep 30; pin led off, or: rule "
        "create lunch at 12:00 once do notify time for lunch\n"
        "rule create NAME after SECONDS do ACTIONS - only once, for everything that is to happen in some time, for "
        "example in 10 minutes: rule create bye after 10m do pin led off. What is to happen now is not part of the "
        "rule: do it with a command first", cmd_create, 2, SHELL_OPT_ARG_RAW),
    SHELL_CMD_ARG(test, NULL, "rule test NAME when|every|at|after ... do ACTIONS - only if the user wants to test or "
        "try a rule: the same as rule create, but it is gone after a restart", cmd_create, 2, SHELL_OPT_ARG_RAW),
    SHELL_CMD_ARG(rm, NULL, "rule rm NAME - end and delete a rule, its pins are switched off", cmd_rm, 2,
        SHELL_OPT_ARG_RAW),
    SHELL_CMD_ARG(list, NULL, "rule list - all rules. The LLM is told them with every message", cmd_list, 1, 0),
    SHELL_CMD_ARG(manual, NULL, "rule manual - all ACTIONS and more about rules: several cases, another limit for "
        "the way back", cmd_manual, 1, 0),
    SHELL_SUBCMD_SET_END);
SHELL_CMD_ARG_REGISTER(rule, &rule_commands, "what to do when", cmd_rule, 1, SHELL_OPT_ARG_CHECK_SKIP);

/* A function that provides the result of a built-in one. It is called once before, to see whether it
 * works; not at boot, where the device may not be ready yet.
 */
static int cmd_input(const struct shell *sh, size_t argc, char **argv)
{
    static char text[256];
    struct rule rule = {
        .kind = RULE_EVERY, .period_ms = INPUT_PERIOD_MS, .num_branches = 1, .branch[0].num_steps = 1,
        .step[0].action = RULE_CALL,
    };
    struct runtime_source source = { .s = text };
    const struct fasm_builtin *builtin;
    int32_t args[COMMAND_MAX_ARGS] = { 0 }, value;
    char name[FASM_MAX_VAR + 6], note[112] = "";
    int ret;

    if (strlen(argv[1]) > FASM_MAX_VAR) {
        shell_print(sh, "error: the name '%s' is longer than %d characters", argv[1], FASM_MAX_VAR);
        return -EINVAL;
    }
    ret = command_find_builtin(sh, argv[2], argc - 3, &builtin);
    ret = ret != 0 ? ret : command_parse_numbers(sh, argc - 3, argv + 3, args);
    if (ret == 0 && !console_is_unattended()) {
        ret = command_call_builtin(sh, builtin, args, &value);
        snprintf(note, sizeof(note), ", %s is %d now. Nothing uses it yet: next, make the rule with "
            "it", argv[1], (int)value);
    }
    if (ret != 0) {
        return ret;
    }
    snprintf(name, sizeof(name), "read_%s", argv[1]);
    isa_write_call(text, sizeof(text), name, argv[1], builtin->name, args, builtin->num_args);
    source.len = strlen(text);
    return start(sh, name, command_input.line, true, &rule, &source, 1, note);
}
#ifdef BOARD_I2C
#define INPUT_HELP                                                                                \
    "input NAME i2c_read DEVICE REGISTER BYTES - only for a rule about an I2C device whose address and register " \
    "the user gave, before the rule: from now on, read it every second and provide the number as NAME for " \
    "conditions. Instead of i2c_read, also a function of yours or i2c_direct_read DEVICE SKIP BYTES"
#else
#define INPUT_HELP "input NAME FUNCTION NUMBER... - provide a value for conditions, read every second"
#endif
SHELL_CMD_ARG_REGISTER(input, NULL, INPUT_HELP, cmd_input, 3, COMMAND_MAX_ARGS);

int command_blink(const struct shell *sh, const struct fasm_pin *pin, uint32_t ms)
{
    struct rule rule = {
        .kind = RULE_AFTER, .num_branches = 1, .branch[0].num_steps = 1, .gpio_used = BIT(pin->gpio),
        .step[0] = { .action = RULE_BLINK, .gpio = pin->gpio, .arg = ms },
    };
    char name[MAX_PIN_NAME + 7];
    size_t failed;

    snprintf(name, sizeof(name), "%s_blink", pin->name);
    if (!command_confirm_pins(sh, rule.gpio_used)) {
        return -ECANCELED;
    }
    if (runtime_start_rule(name, &rule, NULL, 0, &command_fasm, &failed) != RUNTIME_OK) {
        return command_print_error(sh, RUNTIME_E_FULL, "", 0);
    }
    rule_list_add(name, command_input.line, false, false);
    shell_print(sh, "ok: %s is active, %s toggles every %u ms", name, pin->name, (unsigned int)ms);
    return 0;
}

void command_end_blink(const struct fasm_pin *pin)
{
    char name[MAX_PIN_NAME + 7];

    snprintf(name, sizeof(name), "%s_blink", pin->name);
    runtime_stop_rule(name);
    rule_list_remove(name);
}
