/* What several commands need, see commands.h */
#include <errno.h>
#include <string.h>

#include "commands.h"
#include "console.h"

bool command_ask_pins(uint32_t mask)
{
    for (size_t i = 0; i < NUM_PINS; i++) {
        if ((mask & BIT(pins[i].gpio)) == 0 || !pins[i].confirm) {
            continue;
        }
        printk("About to use %s (GPIO%u). ", pins[i].name, pins[i].gpio);
        if (!console_confirm("Continue?")) {
            return false;
        }
    }
    return true;
}

bool command_confirm_pins(const struct shell *sh, uint32_t mask)
{
    bool ok = command_ask_pins(mask);

    if (!ok) {
        shell_print(sh, COMMAND_REFUSED);
    }
    return ok;
}

struct fasm command_fasm;

/* "error: line 5 "li a7, 3": ". LLMs are bad at counting lines, so quote it. */
int command_print_error(const struct shell *sh, enum runtime_err err, const char *source, size_t len)
{
    const struct fasm *as = &command_fasm;
    const char *end = source + len;

    if (err == RUNTIME_E_FULL) {
        shell_print(sh, "error: there are too many rules or functions in them, see status. Delete one first");
        return -EBUSY;
    }
    if (as->err_line == 0) {
        shell_print(sh, "error: %s: %s", fasm_err_name(as->err), as->err_msg);
        return -ENOEXEC;
    }
    for (unsigned int i = 1; i < as->err_line; i++) {
        const char *next = memchr(source, '\n', (size_t)(end - source));

        source = next != NULL ? next + 1 : end;
    }
    while (source < end && (*source == ' ' || *source == '\t')) {
        source++;
    }
    len = 0;
    while (source + len < end && len < 80 && source[len] != '\r' && source[len] != '\n') {
        len++;
    }
    shell_print(sh, "error: line %u \"%.*s\": %s: %s", as->err_line, (int)len, source,
        fasm_err_name(as->err), as->err_msg);
    return -ENOEXEC;
}

int command_check_args(const struct shell *sh, size_t num_args)
{
    const struct fasm *as = &command_fasm;

    if (num_args == as->num_args) {
        return 0;
    }
    if (as->num_args == 0) {
        shell_print(sh, "error: %s uses no numbers, but got %u", as->name, (unsigned int)num_args);
    }
    else {
        shell_print(sh, "error: %s needs %u numbers, but got %u: it reads %s to %s without writing them before. For example "
            "function call %s 25, or a sensor value such as temp.die_temp. Conditions give no numbers", as->name, as->num_args,
            (unsigned int)num_args, isa_arg_name(0), isa_arg_name(as->num_args - 1U), as->name);
    }
    return -EINVAL;
}
