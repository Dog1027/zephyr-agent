#include "rules.h"

#include <string.h>

#include <zephyr/kernel.h>

#include "rule_list.h"
#include "runtime.h"
#include "shell.h"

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
