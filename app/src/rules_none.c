/* Instead of the rules, without CONFIG_APP_RULES */
#include <zephyr/sys/util.h>

#include "commands/commands.h"
#include "rules.h"

bool rules_load(void)
{
    return false;
}

void rules_start_saved(void)
{
}

void rules_forget_finished(void)
{
}

bool rules_exists(const char *name)
{
    ARG_UNUSED(name);
    return false;
}

const char *rules_next_using(const char *function, size_t *i, size_t *num_args)
{
    ARG_UNUSED(function);
    ARG_UNUSED(i);
    ARG_UNUSED(num_args);
    return NULL;
}

const char *rules_next_saved_using(const char *function, size_t *i)
{
    ARG_UNUSED(function);
    ARG_UNUSED(i);
    return NULL;
}

void rules_update_function(const char *function, void (*replace)(uint8_t slot))
{
    ARG_UNUSED(function);
    ARG_UNUSED(replace);
}

void command_print_rules(const struct shell *sh)
{
    ARG_UNUSED(sh);
}
