#include "shell.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/shell/shell.h>
#include <zephyr/shell/shell_dummy.h>
#include <zephyr/sys/util.h>

#include "isa.h"

/* The only check, and the same for all commands: what is not listed here is not run. To add a
 * command, also one of Zephyr's own, add a line.
 */
static const struct allowed {
    const char *cmd; /* first word or words */
    const char *args;
    const char *help;
} allowed[] = {
    { "status", "", "inputs, pins and functions" },
    { "pin", "PIN on|off", "switch an output pin once, right now" },
    { "rule", "NAME PIN on INPUT>N off INPUT<N", "permanent: switch the pin at limits (or on < and off >)" },
    { "rule", "NAME PIN blink MS", "permanent: toggle the pin every MS" },
    { "func load", "<<END", "load the assembly function in the next lines, up to END" },
    { "func rm", "NAME", "stop and remove a rule or function" },
    { "help asm", "", "the assembly manual, read it before func load" },
    { "help", "", "this list" },
#ifdef CONFIG_I2C_SHELL
    { "i2c scan", "BUS", "find devices" },
    { "i2c read", "BUS ADDR REG [BYTES]", "read registers, numbers are hexadecimal" },
    { "i2c direct_read", "BUS ADDR [BYTES]", "read without a register address" },
    { "i2c write", "BUS ADDR REG [BYTE...]", "write registers" },
#endif
};

/* The command being run, for the handlers */
static struct {
    const char *body; /* what follows the command line */
    size_t body_len;
    const char *note; /* printed by help before anything else */
    enum tools_status status;
} current;

/* Of the tools */
static char result[1024];

static const char *line_end(const char *s)
{
    return s + strcspn(s, "\n");
}

const char *shell_find(const char *s, size_t *len)
{
    const char *end, *mark;
    size_t mark_len;

    for (;; s = end + 1) {
        s += strspn(s, " \t\r");
        end = line_end(s);
        if (*s == '$') {
            break;
        }
        if (*end == '\0') {
            return NULL;
        }
    }

    mark = strstr(s, "<<");
    if (mark != NULL && mark < end) {
        mark += 2 + strspn(mark + 2, " -'\"");
        mark_len = strcspn(mark, " '\"\r\n");
        while (*end != '\0') {
            const char *line = end + 1;

            line += strspn(line, " \t");
            end = line_end(line);
            if ((mark_len > 0 && strncmp(line, mark, mark_len) == 0
                    && strspn(line + mark_len, " \t\r") == (size_t)(end - line) - mark_len)
                || strncmp(line, "```", 3) == 0) {
                break;
            }
        }
    }
    *len = (size_t)(end - s);
    return s;
}

static void print_list(const struct shell *sh)
{
    for (size_t i = 0; i < ARRAY_SIZE(allowed); i++) {
        shell_print(sh, "%s %s - %s", allowed[i].cmd, allowed[i].args, allowed[i].help);
    }
}

void shell_describe(struct mj_out *out)
{
    for (size_t i = 0; i < ARRAY_SIZE(allowed); i++) {
        mj_text(out, allowed[i].cmd);
        mj_text(out, " ");
        mj_text(out, allowed[i].args);
        mj_text(out, " - ");
        mj_text(out, allowed[i].help);
        mj_text(out, "\n");
    }
}

static void print_manual(const struct shell *sh)
{
    shell_print(sh, SHELL_MANUAL_TITLE);
    shell_print(sh, "The first line is .func name, the second line is .period ms, which is a multiple "
                    "of 10. The function is called once per period and must run to ret.");
    shell_print(sh, "%s%s", isa_manual, isa_example);
}

/* --- Our commands --- */

static int print_result(const struct shell *sh)
{
    shell_print(sh, "%s", result);
    return strncmp(result, "error", 5) == 0 ? -EINVAL : 0;
}

static int run_tool(const struct shell *sh, const char *name, const char *args)
{
    current.status = tools_call(name, mj_parse(args, strlen(args)), result, sizeof(result));
    return print_result(sh);
}

/* As a JSON string. Names never need more, longer ones are unknown anyway. */
static const char *quoted(const char *s, char buf[40])
{
    bool plain = strpbrk(s, "\"\\") == NULL;

    snprintf(buf, 40, "\"%.36s\"", plain ? s : "?");
    return buf;
}

static int cmd_status(const struct shell *sh, size_t argc, char **argv)
{
    return run_tool(sh, "get_status", "{}");
}
SHELL_CMD_ARG_REGISTER(status, NULL, "status", cmd_status, 1, 0);

static int cmd_pin(const struct shell *sh, size_t argc, char **argv)
{
    char args[80], pin[40];
    bool on = strcmp(argv[2], "on") == 0;

    if (!on && strcmp(argv[2], "off") != 0) {
        shell_print(sh, "error: write on or off, for example: pin led on");
        return -EINVAL;
    }
    snprintf(args, sizeof(args), "{\"pin\":%s,\"on\":%s}", quoted(argv[1], pin), on ? "true" : "false");
    return run_tool(sh, "set_pin", args);
}
SHELL_CMD_ARG_REGISTER(pin, NULL, "pin PIN on|off", cmd_pin, 3, 0);

/* "temp>45", also with >= or <=. Returns what follows, or NULL. */
static const char *limit(const char *s, char input[16], char *op, long *value)
{
    size_t n = strcspn(s, "<>=");
    char *end;

    if (n == 0 || n >= 16 || (s[n] != '<' && s[n] != '>')) {
        return NULL;
    }
    memcpy(input, s, n);
    input[n] = '\0';
    *op = s[n];
    s += n + 1;
    if (*s == '=') {
        s++;
        *value = strtol(s, &end, 10) + (*op == '>' ? -1 : 1);
    }
    else {
        *value = strtol(s, &end, 10);
    }
    return end == s ? NULL : end;
}

static int cmd_rule(const struct shell *sh, size_t argc, char **argv)
{
    char args[240], name[40], pin[40], in[40];
    char on_input[16], off_input[16];
    char text[80] = "";
    char on_op, off_op;
    long on, off;
    const char *s = text;

    quoted(argv[1], name);
    quoted(argv[2], pin);
    if (strcmp(argv[3], "blink") == 0 && argc <= 5) {
        char *end = "";
        long ms = argc == 5 ? strtol(argv[4], &end, 10) : 500;

        if (*end != '\0' && strcmp(end, "ms") != 0) {
            shell_print(sh, "error: MS must be a number, for example: rule r1 led blink 500");
            return -EINVAL;
        }
        snprintf(args, sizeof(args), "{\"type\":\"blink\",\"name\":%s,\"pin\":%s,\"period_ms\":%ld}",
            name, pin, ms);
        return run_tool(sh, "add_rule", args);
    }

    /* Spaces make no difference: "on temp > 45" */
    for (size_t i = 3; i < argc; i++) {
        strncat(text, argv[i], sizeof(text) - 1 - strlen(text));
    }
    s = strncmp(s, "on", 2) == 0 ? limit(s + 2, on_input, &on_op, &on) : NULL;
    s = s != NULL && strncmp(s, "off", 3) == 0 ? limit(s + 3, off_input, &off_op, &off) : NULL;
    if (s == NULL || *s != '\0' || strcmp(on_input, off_input) != 0 || on_op == off_op) {
        shell_print(sh, "error: rule needs one input with one limit for on and one for off, in opposite "
                        "directions, for example: rule r1 led on temp>45 off temp<42. For anything "
                        "else write a function, see help asm");
        return -EINVAL;
    }
    if (on_op == '>' ? off > on + 1 : off < on - 1) {
        shell_print(sh, "error: the ranges for on and off overlap. If the pin should be on between two "
                        "limits, rule cannot do it: write a function, see help asm");
        return -EINVAL;
    }
    /* "on >= 45 off < 45": the same limit for both */
    off = on_op == '>' ? MIN(off, on) : MAX(off, on);
    snprintf(args, sizeof(args),
        "{\"type\":\"%s\",\"name\":%s,\"pin\":%s,\"input\":%s,\"on_value\":%ld,\"off_value\":%ld}",
        on_op == '>' ? "above" : "below", name, pin, quoted(on_input, in), on, off);
    return run_tool(sh, "add_rule", args);
}
SHELL_CMD_ARG_REGISTER(rule, NULL, "rule NAME PIN on INPUT>N off INPUT<N, or rule NAME PIN blink MS",
    cmd_rule, 4, 8);

static int cmd_func_load(const struct shell *sh, size_t argc, char **argv)
{
    const char *end = current.body + current.body_len;
    const char *start = strstr(current.body, ".func");
    const char *last = end;

    if (start == NULL || start >= end) {
        shell_print(sh, "error: no program. Write func load <<END, then the lines of the program "
                        "starting with .func, then END");
        return -EINVAL;
    }
    /* Without the line of the end mark, which is the last one unless it was forgotten */
    while (last > start && last[-1] != '\n') {
        last--;
    }
    if (last == start || strncmp(last + strspn(last, " \t"), "ret", 3) == 0) {
        last = end;
    }
    current.status = tools_load_program(start, (size_t)(last - start), result, sizeof(result));
    return print_result(sh);
}

static int cmd_func_rm(const struct shell *sh, size_t argc, char **argv)
{
    char args[80], name[40];

    snprintf(args, sizeof(args), "{\"name\":%s}", quoted(argv[1], name));
    return run_tool(sh, "remove_function", args);
}
SHELL_STATIC_SUBCMD_SET_CREATE(func_commands,
    SHELL_CMD_ARG(load, NULL, "func load <<END", cmd_func_load, 1, 1),
    SHELL_CMD_ARG(rm, NULL, "func rm NAME", cmd_func_rm, 2, 0), SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(func, &func_commands, "func load <<END, or func rm NAME", NULL);

static int cmd_help(const struct shell *sh, size_t argc, char **argv)
{
    if (current.note != NULL) {
        shell_print(sh, "%s", current.note);
    }
    if (argc == 2 && strcmp(argv[1], "asm") == 0) {
        print_manual(sh);
    }
    else {
        print_list(sh);
    }
    return 0;
}
SHELL_CMD_ARG_REGISTER(help, NULL, "help, or help asm", cmd_help, 1, 1);

/* --- Running them --- */

static bool matches(const char *line, const char *cmd)
{
    while (true) {
        size_t n = strcspn(cmd, " ");

        line += strspn(line, " \t");
        if (strncmp(line, cmd, n) != 0 || (line[n] != '\0' && line[n] != ' ' && line[n] != '\t')) {
            return false;
        }
        if (cmd[n] == '\0') {
            return true;
        }
        line += n;
        cmd += n + 1;
    }
}

static bool is_allowed(const char *line)
{
    for (size_t i = 0; i < ARRAY_SIZE(allowed); i++) {
        if (matches(line, allowed[i].cmd)) {
            return true;
        }
    }
    return false;
}

/* What the shell printed, without \r and empty lines around it */
static const char *output(const struct shell *sh, bool failed)
{
    size_t len, n = 0;
    char *s = (char *)shell_backend_dummy_get_output(sh, &len);

    for (size_t i = 0; i < len; i++) {
        if (s[i] != '\r' && (n > 0 || s[i] != '\n')) {
            s[n++] = s[i];
        }
    }
    while (n > 0 && s[n - 1] == '\n') {
        n--;
    }
    s[n] = '\0';
    if (failed && strncmp(s, "error", 5) != 0) {
        static const char prefix[] = "error: ";

        n = MIN(n, CONFIG_SHELL_BACKEND_DUMMY_BUF_SIZE - sizeof(prefix));
        memmove(s + sizeof(prefix) - 1, s, n);
        memcpy(s, prefix, sizeof(prefix) - 1);
        s[sizeof(prefix) - 1 + n] = '\0';
    }
    return s[0] != '\0' ? s : "ok";
}

const char *shell_run(const char *cmd, size_t len, bool knows_manual, enum tools_status *status)
{
    const struct shell *sh = shell_backend_dummy_get_ptr();
    char line[CONFIG_SHELL_CMD_BUFF_SIZE];
    size_t line_len;
    char *comment;
    int ret;

    *status = TOOLS_NO_CHANGE;
    if (*cmd == '.') { /* a program without the command */
        strcpy(line, "func load");
        line_len = 0;
    }
    else {
        const char *start = cmd + strspn(cmd, "$ \t");
        size_t n = MIN(strcspn(start, "\r\n"), len - (size_t)(start - cmd));

        if (n >= sizeof(line)) {
            return "error: the command line is too long";
        }
        memcpy(line, start, n);
        line[n] = '\0';
        line_len = (size_t)(start - cmd) + n;
        comment = strstr(line, " #");
        if (comment != NULL) {
            *comment = '\0';
        }
    }

    shell_backend_dummy_clear_output(sh);
    current.note = NULL;
    if (!is_allowed(line)) {
        current.note = "error: no such command. This is not Linux, there are only:";
        shell_execute_cmd(sh, "help");
        return output(sh, true);
    }
    current.body = cmd + line_len;
    current.body_len = len - line_len;
    current.status = TOOLS_NO_CHANGE;
    if (matches(line, "func load") && !knows_manual) {
        current.note = "Not loaded yet, because you have not read the manual. Here it is. Write the "
                       "program according to it and use func load again.";
        shell_execute_cmd(sh, "help asm");
        return output(sh, false);
    }
    ret = shell_execute_cmd(sh, line);
    *status = current.status;
    return output(sh, ret != 0 && current.status != TOOLS_REFUSED);
}
