/* Instead of everything about assembly, without CONFIG_APP_FUNCTION. Rules cannot name a function then, so nothing is ever
 * in a slot.
 */
#include <errno.h>

#include <zephyr/sys/util.h>

#include "commands/commands.h"
#include "functions.h"

void functions_load(void)
{
}

const char *functions_name(size_t i)
{
    ARG_UNUSED(i);
    return NULL;
}

bool functions_exists(const char *name)
{
    ARG_UNUSED(name);
    return false;
}

int functions_save(const char *name)
{
    ARG_UNUSED(name);
    return -ENOENT;
}

int32_t functions_run(uint8_t slot, const char *caller, const int32_t args[APP_MAX_ARGS], int32_t *result)
{
    ARG_UNUSED(slot);
    ARG_UNUSED(caller);
    ARG_UNUSED(args);
    *result = 0;
    return -1;
}

uint32_t functions_gpio_used(uint8_t slot)
{
    ARG_UNUSED(slot);
    return 0;
}

void functions_free(uint8_t slot)
{
    ARG_UNUSED(slot);
}

size_t functions_in_use(void)
{
    return 0;
}

int command_prepare_call(const struct shell *sh, const char *name, size_t num_args, uint8_t *slot)
{
    ARG_UNUSED(name);
    ARG_UNUSED(num_args);
    ARG_UNUSED(slot);
    shell_print(sh, "error: this firmware has no functions");
    return -ENOTSUP;
}

void command_print_functions(const struct shell *sh)
{
    ARG_UNUSED(sh);
}
