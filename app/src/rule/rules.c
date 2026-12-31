#include "rules.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>

#include "functions.h"
#include "rule_list.h"
#include "rule_make.h"
#include "runtime.h"
#include "shell.h"

#define CREATE "rule create "
#define TEST   "rule test "
/* So that a test can also become a saved rule */
#define MAX_LINE (RULE_LIST_MAX_COMMAND - (int)(sizeof(CREATE) - sizeof(TEST)))

/* --- Names --- */

static bool is_word(const char *s, const char *const *words)
{
    while (*words != NULL && strcmp(s, *words) != 0) {
        words++;
    }
    return *words != NULL;
}

/* Writes an error and returns it if a rule cannot have this name */
static int check_name(const char *name, char *error, size_t cap)
{
    static const char *const reserved[] = { "when", "if", "every", "after", "at", "create", "add", "test", "rm", "list",
        "NAME", NULL };

    if (is_word(name, reserved)) {
        snprintf(error, cap, "the name is missing before '%s', for example rule create night when ...", name);
        return -EINVAL;
    }
    for (const char *c = name; *c != '\0'; c++) {
        if (!(*c >= 'a' && *c <= 'z') && !(*c >= 'A' && *c <= 'Z') && !(*c >= '0' && *c <= '9') && *c != '_'
            && *c != '-') {
            snprintf(error, cap, "the name '%s' may only have letters, digits, _ and -", name);
            return -EINVAL;
        }
    }
    if (name[0] == '\0' || strlen(name) > APP_MAX_NAME) {
        snprintf(error, cap, "the name must have 1 to %d characters", APP_MAX_NAME);
        return -EINVAL;
    }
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
        char word[APP_MAX_NAME + 1];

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

void rule_read_name(const char *text, char *name, size_t cap)
{
    snprintf(name, cap, "%s", text);
    for (size_t n = strlen(name); n > 0 && name[n - 1] == ' '; n--) {
        name[n - 1] = '\0';
    }
    for (char *c = name; *c != '\0'; c++) { /* as in parse_name() */
        *c = *c == ' ' ? '_' : *c;
    }
}

/* --- Starting --- */

/* All functions that the rule calls, or none */
static int prepare_calls(const struct rule_calls *calls, uint8_t slots[RULE_MAX_CALLS], struct rule_made *made)
{
    for (size_t i = 0; i < calls->num; i++) {
        int ret = functions_prepare(calls->call[i].name, calls->call[i].num_args, &slots[i]);

        if (ret != 0) {
            made->call = ret != -EBUSY ? &calls->call[i] : NULL;
            while (i > 0) {
                functions_free(slots[--i]);
            }
            return ret;
        }
    }
    return 0;
}

/* With the functions that it uses. Does not write what is already saved. */
static int save_rule(const char *name, const char *command)
{
    struct runtime_info info = { 0 };
    int ret;

    runtime_find_rule(name, &info);
    ret = rule_list_add(name, command, true, info.once);
    for (size_t i = 0; ret == 0 && functions_name(i) != NULL; i++) {
        if (rule_list_uses(command, functions_name(i))) {
            ret = functions_save(functions_name(i));
        }
    }
    return ret;
}

/* Starts it, and keeps the command if save */
static int start(const char *line, bool save, const struct rule *rule, const struct rule_calls *calls, struct rule_made *made)
{
    uint8_t slots[RULE_MAX_CALLS];
    int ret;

    if (strlen(line) > MAX_LINE) {
        snprintf(made->error, sizeof(made->error), "the rule is too long, all of it may have %d bytes", MAX_LINE);
        return -E2BIG;
    }
    if (!rule_list_has_room(made->name, save)) {
        return -EBUSY;
    }
    ret = prepare_calls(calls, slots, made);
    if (ret != 0) {
        return ret;
    }
    if (runtime_start_rule(made->name, rule, calls, slots) != RUNTIME_OK) {
        return -EBUSY;
    }
    made->after = rule->kind == RULE_AFTER;
    made->once = rule->once;
    if (save && made->after) { /* nobody knows how much time is left after a restart */
        rule_list_remove(made->name);
    }
    made->save_error = save && !made->after ? save_rule(made->name, line) : rule_list_add(made->name, line, false, false);
    return 0;
}

int rule_make(const char *text, bool save, struct rule_made *made)
{
    static char line[CONFIG_SHELL_CMD_BUFF_SIZE + sizeof(CREATE)];
    static struct rule rule;
    static struct rule_calls calls; /* made->call stays valid */
    int ret;

    memset(made, 0, sizeof(*made));
    text = parse_name(text, made->name, sizeof(made->name));
    ret = check_name(made->name, made->error, sizeof(made->error));
    if (ret != 0) {
        return ret;
    }
    if (!rule_parse(&rule, &calls, text, made->error, sizeof(made->error))) {
        return -EINVAL;
    }
    made->error[0] = '\0';
    snprintf(line, sizeof(line), "%s%s %s", save ? CREATE : TEST, made->name, text);
    return start(line, save, &rule, &calls, made);
}

bool rule_shares_pin(const char *name, struct runtime_info *other)
{
    struct runtime_info info;

    if (!runtime_find_rule(name, &info)) {
        return false;
    }
    for (size_t i = 0; i < RUNTIME_MAX_RULES; i++) {
        if (runtime_get_rule(i, other) && strcmp(other->name, name) != 0 && (other->gpio_used & info.gpio_used) != 0) {
            return true;
        }
    }
    return false;
}

/* --- Ending --- */

int rule_remove(const char *name, const char **before)
{
    const char *saved = rule_list_saved_command(name);
    bool was_test = saved != NULL && rule_list_command(name) != saved;
    bool active = runtime_stop_rule(name) == RUNTIME_OK;
    int ret;

    *before = NULL;
    if (was_test && active) {
        *before = saved + strlen(CREATE);
        return rule_list_remove_unsaved(name);
    }
    ret = rule_list_remove(name);
    if (ret != 0 && ret != -ENOENT) {
        return -EIO;
    }
    return active ? 0 : ret;
}

/* --- For the rest of the firmware, see rules.h --- */

bool rules_load(void)
{
    return rule_list_load();
}

void rules_start_saved(void)
{
    static char command[RULE_LIST_MAX_COMMAND + 1];

    for (size_t i = 0; i < RULE_LIST_MAX; i++) {
        const char *name = rule_list_name(i);
        struct shell_result result;

        if (name == NULL) {
            continue;
        }
        strcpy(command, rule_list_command(name)); /* starting it writes to the list */
        result = shell_run(command, strlen(command), true);
        if (result.failed) {
            printk("%s was not started: %s\n", name, result.output);
        }
        else {
            printk("Started %s\n", name);
        }
    }
}

void rules_forget_finished(void)
{
    rule_list_forget_finished();
}

bool rules_exists(const char *name)
{
    return rule_list_command(name) != NULL;
}

const char *rules_next_using(const char *function, size_t *i, size_t *num_args)
{
    const struct rule_call *call;
    const char *name = runtime_next_rule_using(function, i, &call);

    if (name != NULL) {
        *num_args = call->num_args;
    }
    return name;
}

const char *rules_next_saved_using(const char *function, size_t *i)
{
    while (*i < RULE_LIST_MAX) {
        const char *name = rule_list_name((*i)++);
        const char *command = name != NULL ? rule_list_saved_command(name) : NULL;

        if (command != NULL && rule_list_uses(command, function)) {
            return name;
        }
    }
    return NULL;
}

void rules_update_function(const char *function, void (*replace)(uint8_t slot))
{
    runtime_update_function(function, replace);
}
