/* What goes on without the LLM: rule and input, which is a rule as well. Also rm and save. See task.h for the
 * language.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "commands.h"
#include "console.h"
#include "isa.h"
#include "programs.h"
#include "rule_list.h"
#include "runtime.h"
#include "task.h"

#define INPUT_PERIOD_MS 1000

static bool is_word(const char *s, const char *const *words)
{
    while (*words != NULL && strcmp(s, *words) != 0) {
        words++;
    }
    return *words != NULL;
}

int command_check_name(const struct shell *sh, const char *name)
{
    static const char *const reserved[] = { "when", "if", "every", "after", "at", "add", "set", "NAME", NULL };

    if (is_word(name, reserved)) {
        shell_print(sh, "error: the name is missing before '%s', for example rule night when ...", name);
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

/* The source of what a call action names: a program, or one that calls a function with its numbers */
static int find_source(const struct shell *sh, const struct task_call *call, char *buf, size_t cap,
    struct runtime_source *source)
{
    const struct fasm_call *function;
    int ret;

    source->s = programs_source(call->name, &source->len);
    if (source->s != NULL) {
        if (call->num_args > 0) {
            shell_print(sh, "error: in a rule, a program is called without numbers");
            return -EINVAL;
        }
        return 0;
    }
    ret = command_find_call(sh, call->name, call->num_args, &function);
    if (ret != 0) {
        return ret;
    }
    isa_write_call(buf, cap, call->name, NULL, function->name, call->args, call->num_args);
    source->s = buf;
    source->len = strlen(buf);
    return 0;
}

/* What the LLM often forgets. Not at boot. */
static void print_hints(const struct shell *sh, const char *name, uint32_t gpio_used)
{
    struct runtime_info info, other;

    if (console_is_unattended() || !runtime_find(name, &info)) {
        return;
    }
    for (size_t i = 0; i < RUNTIME_MAX_RULES; i++) {
        if (runtime_get(i, &other) && strcmp(other.name, name) != 0 && (other.gpio_used & gpio_used) != 0) {
            shell_print(sh, "Rule %s switches the same pin, and the last action counts. If they disturb each other, make a "
                            "single rule for all cases, rule NAME when ... do ... else when ... do ... else ..., and rm the others", other.name);
            break;
        }
    }
    if (!info.once) {
        shell_print(sh, "It ends when the board restarts. Only if the user asked that it still works after a restart, now call: save %s", name);
    }
}

/* Starts it and keeps the command. Returns like a command. */
static int start(const struct shell *sh, const char *name, const char *line, struct task *task, const struct runtime_source *sources,
    size_t num, const char *note)
{
    uint32_t gpio_used = task->gpio_used;
    enum runtime_err err;
    size_t failed = 0;

    for (size_t i = 0; i < num; i++) {
        err = runtime_check(sources[i].s, sources[i].len, &command_fasm);
        if (err != RUNTIME_OK) {
            return command_print_error(sh, err, sources[i].s, sources[i].len);
        }
        gpio_used |= command_fasm.gpio_used;
    }
    if (!command_confirm_pins(sh, gpio_used)) {
        return -ECANCELED;
    }
    err = runtime_start_rule(name, task, sources, num, &command_fasm, &failed);
    if (err != RUNTIME_OK) {
        return command_print_error(sh, err, sources[failed].s, sources[failed].len);
    }
    rule_list_add(name, line);
    shell_print(sh, "ok: %s is %s%s", name, task->kind == TASK_AFTER || task->once ? "waiting for its time" : "active", note);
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

/* Without arguments: lists them. Otherwise, argv[1] is all the text after the command. */
static int cmd_rule(const struct shell *sh, size_t argc, char **argv)
{
    static char line[CONFIG_SHELL_CMD_BUFF_SIZE + 8];
    char name[FASM_MAX_NAME + 2]; /* one more, to see that it is too long */
    const char *text;
    static struct task task;
    static struct task_calls calls;
    static char generated[TASK_MAX_CALLS][256];
    struct runtime_source sources[TASK_MAX_CALLS] = { 0 };
    char error[256];
    int ret;

    if (argc == 1) {
        command_print_rules(sh);
        return 0;
    }
    text = parse_name(argv[1], name, sizeof(name));
    ret = command_check_name(sh, name);
    if (ret != 0) {
        return ret;
    }
    if (!task_parse(&task, &calls, text, error, sizeof(error))) {
        shell_print(sh, "error: %s", error);
        return -EINVAL;
    }
    for (size_t i = 0; i < calls.num; i++) {
        ret = find_source(sh, &calls.call[i], generated[i], sizeof(generated[i]), &sources[i]);
        if (ret != 0) {
            return ret;
        }
    }
    snprintf(line, sizeof(line), "rule %s %s", name, text);
    return start(sh, name, line, &task, sources, calls.num, "");
}
SHELL_CMD_ARG_REGISTER(rule, NULL, "what to do when", cmd_rule, 1, SHELL_OPT_ARG_RAW);

/* A program that provides the result of a function. It is called once before, to see whether it
 * works; not at boot, where the device may not be ready yet.
 */
static int cmd_input(const struct shell *sh, size_t argc, char **argv)
{
    static char text[256];
    struct task task = {
        .kind = TASK_EVERY, .period_ms = INPUT_PERIOD_MS, .num_branches = 1, .branch[0].num_steps = 1,
        .step[0].action = TASK_CALL,
    };
    struct runtime_source source = { .s = text };
    const struct fasm_call *function;
    int32_t args[COMMAND_MAX_ARGS] = { 0 }, value;
    char name[FASM_MAX_VAR + 6], note[112] = "";
    int ret;

    if (strlen(argv[1]) > FASM_MAX_VAR) {
        shell_print(sh, "error: the name '%s' is longer than %d characters", argv[1], FASM_MAX_VAR);
        return -EINVAL;
    }
    ret = command_find_call(sh, argv[2], argc - 3, &function);
    ret = ret != 0 ? ret : command_parse_numbers(sh, argc - 3, argv + 3, args);
    if (ret == 0 && !console_is_unattended()) {
        ret = command_call_function(sh, function, args, &value);
        snprintf(note, sizeof(note), ", %s is %d now. Nothing uses it yet: next, make the rule with it", argv[1], (int)value);
    }
    if (ret != 0) {
        return ret;
    }
    snprintf(name, sizeof(name), "read_%s", argv[1]);
    isa_write_call(text, sizeof(text), name, argv[1], function->name, args, function->num_args);
    source.len = strlen(text);
    return start(sh, name, command_input.line, &task, &source, 1, note);
}
SHELL_CMD_ARG_REGISTER(input, NULL, "provides an input", cmd_input, 3, COMMAND_MAX_ARGS);

int command_blink(const struct shell *sh, const struct fasm_pin *pin, uint32_t ms)
{
    struct task task = {
        .kind = TASK_AFTER, .num_branches = 1, .branch[0].num_steps = 1, .gpio_used = BIT(pin->gpio),
        .step[0] = { .action = TASK_BLINK, .gpio = pin->gpio, .arg = ms },
    };
    char name[MAX_PIN_NAME + 7];
    size_t failed;

    snprintf(name, sizeof(name), "%s_blink", pin->name);
    if (!command_confirm_pins(sh, task.gpio_used)) {
        return -ECANCELED;
    }
    if (runtime_start_rule(name, &task, NULL, 0, &command_fasm, &failed) != RUNTIME_OK) {
        return command_print_error(sh, RUNTIME_E_FULL, "", 0);
    }
    rule_list_add(name, command_input.line);
    shell_print(sh, "ok: %s is active, %s toggles every %u ms", name, pin->name, (unsigned int)ms);
    return 0;
}

void command_end_blink(const struct fasm_pin *pin)
{
    char name[MAX_PIN_NAME + 7];

    snprintf(name, sizeof(name), "%s_blink", pin->name);
    runtime_stop(name);
    rule_list_remove(name);
}

/* For rm and save: also accepts rm rule NAME */
static const char *name_argument(size_t argc, char **argv)
{
    return argc > 2 && (strcmp(argv[1], "rule") == 0 || strcmp(argv[1], "program") == 0) ? argv[2] : argv[1];
}

/* A rule, a program, or both if they have the same name */
static int cmd_rm(const struct shell *sh, size_t argc, char **argv)
{
    const char *name = name_argument(argc, argv);
    struct runtime_info info;
    bool active = runtime_stop(name) == RUNTIME_OK;
    int rule = rule_list_remove(name);
    int program = programs_remove(name);

    if ((rule != 0 && rule != -ENOENT) || (program != 0 && program != -ENOENT)) {
        shell_print(sh, "error: cannot write to the flash, so %s may be there again after a restart", name);
        return -EIO;
    }
    if (active || rule == 0) {
        shell_print(sh, "ok: rule %s is deleted, its pins are off", name);
    }
    if (program == 0) {
        shell_print(sh, "ok: program %s is deleted. Other rules that call it go on", name);
    }
    if (active || rule == 0 || program == 0) {
        return 0;
    }
    shell_fprintf(sh, SHELL_NORMAL, "error: there is no rule or program '%s', only", name);
    for (size_t i = 0; i < RUNTIME_MAX_RULES; i++) {
        if (runtime_get(i, &info)) {
            shell_fprintf(sh, SHELL_NORMAL, " %s", info.name);
        }
    }
    for (size_t i = 0; programs_name(i) != NULL; i++) {
        shell_fprintf(sh, SHELL_NORMAL, " %s", programs_name(i));
    }
    shell_print(sh, "");
    return -ENOENT;
}
SHELL_CMD_ARG_REGISTER(rm, NULL, "deletes a rule or program", cmd_rm, 2, 1);

/* --- save: rules and programs --- */

static bool has_word(const char *line, const char *word)
{
    size_t len = strlen(word);

    for (const char *s = line; (s = strstr(s, word)) != NULL; s += len) {
        if ((s == line || strchr(" ;", s[-1]) != NULL) && (s[len] == '\0' || strchr(" ;", s[len]) != NULL)) {
            return true;
        }
    }
    return false;
}

/* With everything that it needs: the programs that it calls, and the rules that provide its values */
static int save_rule(const struct shell *sh, const struct runtime_info *info)
{
    const char *command = rule_list_command(info->name);
    int ret;

    if (command == NULL) {
        shell_print(sh, "error: the command of %s is longer than %d bytes, so it cannot be saved", info->name,
            RULE_LIST_MAX_COMMAND);
        return -E2BIG;
    }
    ret = rule_list_save(info->name);
    for (size_t i = 0; ret == 0 && programs_name(i) != NULL; i++) {
        if (has_word(command, programs_name(i))) {
            ret = programs_save(programs_name(i));
        }
    }
    if (ret != 0) {
        shell_print(sh, "error: cannot write to the flash (%d)", ret);
        return ret;
    }
    for (size_t i = 0; i < FASM_MAX_VARS; i++) {
        struct runtime_info provider;
        struct runtime_var var;

        if ((info->vars_in & BIT(i)) != 0 && runtime_get_var(i, &var) && rule_list_state(var.writer) != RULE_SAVED
            && runtime_find(var.writer, &provider)) {
            ret = save_rule(sh, &provider);
            if (ret != 0) {
                return ret;
            }
        }
    }
    return 0;
}

static int cmd_save(const struct shell *sh, size_t argc, char **argv)
{
    const char *name = name_argument(argc, argv);
    struct runtime_info info;
    int ret;

    if (!runtime_find(name, &info)) {
        ret = programs_save(name);
        if (ret == -ENOENT) {
            shell_fprintf(sh, SHELL_NORMAL, "error: there is no rule or program '%s', only", name);
            for (size_t i = 0; i < RUNTIME_MAX_RULES; i++) {
                if (runtime_get(i, &info)) {
                    shell_fprintf(sh, SHELL_NORMAL, " %s", info.name);
                }
            }
            for (size_t i = 0; programs_name(i) != NULL; i++) {
                shell_fprintf(sh, SHELL_NORMAL, " %s", programs_name(i));
            }
            shell_print(sh, "");
            return ret;
        }
        if (ret != 0) {
            shell_print(sh, "error: cannot write to the flash (%d)", ret);
            return ret;
        }
    }
    else if (info.once) {
        shell_print(sh, "error: %s happens only once, so there is nothing to keep", name);
        return -EINVAL;
    }
    else if (info.disabled) {
        shell_print(sh, "error: %s was stopped after failures, so it is not saved", name);
        return -EINVAL;
    }
    else {
        ret = save_rule(sh, &info);
        if (ret != 0) {
            return ret;
        }
    }
    shell_print(sh, "ok: %s is saved, it is still there after a restart", name);
    return 0;
}
SHELL_CMD_ARG_REGISTER(save, NULL, "keeps a rule or program over a restart", cmd_save, 2, 1);
