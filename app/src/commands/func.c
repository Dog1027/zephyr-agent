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
    printk("\n--- 函式 %s，每 %u ms 執行一次 ---\n控制腳位：", as.name, (unsigned int)as.period_ms);
    for (size_t i = 0; i < NUM_PINS; i++) {
        if ((as.gpio_used & BIT(pins[i].gpio)) != 0) {
            printk("%s（GPIO%u） ", pins[i].name, pins[i].gpio);
        }
    }
    printk("%s\n%.*s\n", as.gpio_used == 0 ? "無" : "", (int)len, source);
    if (!console_confirm("要載入嗎？")) {
        shell_print(sh, "The user refused.");
        return false;
    }
    return true;
}

int command_load(const struct shell *sh, const char *source, size_t len, bool ask, const char *note)
{
    enum runtime_err err = runtime_check(source, len, &as);

    if (err == RUNTIME_OK) {
        if (ask ? !user_agrees(sh, source, len) : !command_confirm_pins(sh, as.gpio_used)) {
            return -ECANCELED;
        }
        err = runtime_load(source, len, &as);
    }
    if (err != RUNTIME_OK) {
        print_error(sh, err, source, len);
        return -ENOEXEC;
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
                        "program according to it and use func load again.");
        command_print_manual(sh);
        return SHELL_CMD_HELP_PRINTED;
    }
    if (start == NULL || start >= end) {
        shell_print(sh, "error: no program. After func load <<END, write the lines of the program, "
                        "starting with .func, then END");
        return -EINVAL;
    }
    /* Without the line of the end mark, which is the last one unless it was forgotten */
    if (start != command_input.body) {
        while (last > start && last[-1] != '\n') {
            last--;
        }
        if (last == start || strncmp(last + strspn(last, " \t"), "ret", 3) == 0) {
            last = end;
        }
    }
    return command_load(sh, start, (size_t)(last - start), true, "");
}

static int cmd_rm(const struct shell *sh, size_t argc, char **argv)
{
    if (runtime_remove(argv[1]) != RUNTIME_OK) {
        shell_print(sh, "error: no function with this name");
        return -ENOENT;
    }
    shell_print(sh, "ok: %s removed, its pins are off", argv[1]);
    return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(func_commands,
    SHELL_CMD_ARG(load, NULL, "func load <<END", cmd_load, 1, 1),
    SHELL_CMD_ARG(rm, NULL, "func rm NAME", cmd_rm, 2, 0), SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(func, &func_commands, "func load <<END, or func rm NAME", NULL);
