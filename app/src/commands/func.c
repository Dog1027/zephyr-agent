#include <errno.h>
#include <string.h>

#include "commands.h"
#include "console.h"
#include "runtime.h"

static struct fasm as;

/* "error: line 5 "li a7, 3": ". LLMs are bad at counting lines, so quote it. */
static void print_error(const struct shell *sh, enum runtime_err err, const char *source, size_t len)
{
    const char *end = source + len;

    if (err == RUNTIME_E_FULL) {
        shell_print(sh, "error: all %d places are used, remove a function first", RUNTIME_MAX_FUNCS);
        return;
    }
    if (as.err_line == 0) {
        shell_print(sh, "error: %s: %s", fasm_err_name(as.err), as.err_msg);
        return;
    }
    for (unsigned int i = 1; i < as.err_line; i++) {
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
    shell_print(sh, "error: line %u \"%.*s\": %s: %s", as.err_line, (int)len, source,
        fasm_err_name(as.err), as.err_msg);
}

/* The facts come from the program itself, not from the LLM */
static bool user_agrees(const struct shell *sh, const char *source, size_t len)
{
    if (as.period_ms == 0) {
        printk("\n--- program %s, runs once ---\nControls: ", as.name);
    }
    else {
        printk("\n--- function %s, every %u ms ---\nControls: ", as.name, (unsigned int)as.period_ms);
    }
    for (size_t i = 0; i < NUM_PINS; i++) {
        if ((as.gpio_used & BIT(pins[i].gpio)) != 0) {
            printk("%s (GPIO%u) ", pins[i].name, pins[i].gpio);
        }
    }
    printk("%s\n%.*s\n", as.gpio_used == 0 ? "no pins" : "", (int)len, source);
    if (!console_confirm(as.period_ms == 0 ? "Run it?" : "Load it?")) {
        shell_print(sh, "The user refused.");
        return false;
    }
    return true;
}

/* s0 to the last one that is not 0 */
static int print_result(const struct shell *sh, const struct runtime_info *result)
{
    size_t n = ARRAY_SIZE(result->s);

    if (result->last_fail != 0) {
        shell_print(sh, "error: %s ran once and stopped with fail %d", result->name, (int)result->last_fail);
        return -EIO;
    }
    while (n > 1 && result->s[n - 1] == 0) {
        n--;
    }
    shell_fprintf(sh, SHELL_NORMAL, "ok: %s ran once, result:", result->name);
    for (size_t i = 0; i < n; i++) {
        shell_fprintf(sh, SHELL_NORMAL, " s%u=%d", (unsigned int)i, (int)result->s[i]);
    }
    shell_print(sh, "");
    return 0;
}

int command_load(const struct shell *sh, const char *source, size_t len, bool ask, const char *note)
{
    enum runtime_err err = runtime_check(source, len, &as);
    struct runtime_info result;
    bool once = as.period_ms == 0;

    if (err == RUNTIME_OK) {
        if (ask ? !user_agrees(sh, source, len) : !command_confirm_pins(sh, as.gpio_used)) {
            return -ECANCELED;
        }
        err = once ? runtime_run_once(source, len, &as, &result) : runtime_load(source, len, &as);
    }
    if (err != RUNTIME_OK) {
        print_error(sh, err, source, len);
        return -ENOEXEC;
    }
    if (once) {
        return print_result(sh, &result);
    }
    shell_print(sh, "ok: function %s is running every %u ms%s", as.name, (unsigned int)as.period_ms,
        note);
    return 0;
}

static int cmd_load(const struct shell *sh, size_t argc, char **argv)
{
    const char *start = strstr(command_input.body, ".func");
    const char *end = command_input.body + command_input.len;
    const char *last = end;

    if (!command_input.knows_manual) {
        shell_print(sh, "Not loaded yet, because you have not read the manual. Here it is. Write the "
                        "program according to it and use load again.");
        command_print_manual(sh);
        return SHELL_CMD_HELP_PRINTED;
    }
    if (start == NULL || start >= end) {
        shell_print(sh, "error: no program. After load <<EOF, write the lines of the program, "
                        "starting with .func, then EOF");
        return -EINVAL;
    }
    /* Without the line of the end mark, which is the last one unless it was forgotten */
    while (last > start && last[-1] != '\n') {
        last--;
    }
    if (last == start || strncmp(last + strspn(last, " \t"), "ret", 3) == 0) {
        last = end;
    }
    return command_load(sh, start, (size_t)(last - start), true, "");
}

static int cmd_kill(const struct shell *sh, size_t argc, char **argv)
{
    if (runtime_remove(argv[1]) != RUNTIME_OK) {
        shell_print(sh, "error: there is no function '%s'", argv[1]);
        return -ENOENT;
    }
    shell_print(sh, "ok: %s removed, its pins are off", argv[1]);
    return 0;
}

SHELL_CMD_ARG_REGISTER(load, NULL, "loads a function", cmd_load, 1, 1);
SHELL_CMD_ARG_REGISTER(kill, NULL, "removes a function", cmd_kill, 2, 0);
