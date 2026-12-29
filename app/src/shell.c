#include "shell.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/shell/shell.h>
#include <zephyr/shell/shell_dummy.h>
#include <zephyr/sys/util.h>

#include "commands/commands.h"

/* The only check, and the same for all commands: what is not listed here is not run. See
 * commands/commands.h for how to add a command.
 */
static const struct allowed {
    const char *cmd; /* first word or words */
    const char *args;
    const char *help;
    bool changes; /* the board, if it succeeds */
} allowed[] = {
    { "status", "", "inputs, pins and functions" },
    { "pin", "PIN on|off", "switch an output pin once, right now", true },
    { "rule", "PIN on INPUT>N off INPUT<N", "permanent: switch the pin at limits, for example rule led on temp>70 off temp<65, "
        "or the other way round", true },
    { "rule", "PIN blink MS", "permanent: toggle the pin every MS", true },
    { "func load", "<<END", "load the assembly function in the next lines, up to END", true },
    { "func rm", "NAME", "stop and remove a rule or function", true },
    { "help asm", "", "the assembly manual, read it before func load" },
    { "help", "", "this list" },
#ifdef CONFIG_I2C_SHELL
    { "i2c scan", "BUS", "find devices" },
    { "i2c read", "BUS ADDR REG [BYTES]", "read registers, numbers are hexadecimal" },
    { "i2c direct_read", "BUS ADDR [BYTES]", "read without a register address" },
    { "i2c write", "BUS ADDR REG [BYTE...]", "write registers", true },
#endif
};

/* --- Finding commands in an answer --- */

static const char *line_end(const char *s)
{
    return s + strcspn(s, "\n");
}

/* Start of the next line beginning with word, or NULL */
static const char *find_line(const char *s, const char *word)
{
    while (s != NULL) {
        s += strspn(s, " \t\r\n");
        if (strncmp(s, word, strlen(word)) == 0) {
            return s;
        }
        s = strchr(s, '\n');
    }
    return NULL;
}

const char *shell_find(const char *s, size_t *len)
{
    const char *end, *mark;
    size_t mark_len;

    s = find_line(s, "$");
    if (s == NULL) {
        return NULL;
    }
    end = line_end(s);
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

const char *shell_find_program(const char *s, size_t *len)
{
    const char *start = find_line(s, ".func");
    const char *end;

    if (start == NULL || find_line(start, ".period") == NULL) {
        return NULL;
    }
    end = strstr(start, "```");
    *len = end != NULL ? (size_t)(end - start) : strlen(start);
    return start;
}

/* --- Running them --- */

struct command_input command_input;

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

void command_print_list(const struct shell *sh)
{
    for (size_t i = 0; i < ARRAY_SIZE(allowed); i++) {
        shell_print(sh, "%s %s - %s", allowed[i].cmd, allowed[i].args, allowed[i].help);
    }
}

static int cmd_unknown(const struct shell *sh, size_t argc, char **argv)
{
    shell_print(sh, "error: no such command. This is not Linux, there are only:");
    command_print_list(sh);
    return -ENOEXEC;
}
/* Not in the list above, so only shell_run() can use it */
SHELL_CMD_REGISTER(unknown, NULL, NULL, cmd_unknown);

/* Whether the first words of line are those of cmd */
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

static const struct allowed *find_allowed(const char *line)
{
    for (size_t i = 0; i < ARRAY_SIZE(allowed); i++) {
        if (matches(line, allowed[i].cmd)) {
            return &allowed[i];
        }
    }
    return NULL;
}

/* What the shell printed, without \r and empty lines around it. With usage_of, followed by the
 * usage of this command.
 */
static const char *output(const struct shell *sh, bool failed, const char *usage_of)
{
    static const size_t cap = CONFIG_SHELL_BACKEND_DUMMY_BUF_SIZE;
    static const char prefix[] = "error: ";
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
        n = MIN(n, cap - sizeof(prefix));
        memmove(s + sizeof(prefix) - 1, s, n);
        memcpy(s, prefix, sizeof(prefix) - 1);
        n += sizeof(prefix) - 1;
        s[n] = '\0';
    }
    for (size_t i = 0; usage_of != NULL && i < ARRAY_SIZE(allowed); i++) {
        if (n < cap && matches(usage_of, allowed[i].cmd)) {
            n += snprintf(s + n, cap - n, "\nusage: %s %s", allowed[i].cmd, allowed[i].args);
        }
    }
    return s[0] != '\0' ? s : "ok";
}

struct shell_result shell_run(const char *cmd, size_t len, bool knows_manual)
{
    const struct shell *sh = shell_backend_dummy_get_ptr();
    char line[CONFIG_SHELL_CMD_BUFF_SIZE] = "func load"; /* for a program alone */
    struct shell_result result = { 0 };
    const struct allowed *entry;
    int ret;

    command_input = (struct command_input){ .body = cmd, .len = len, .knows_manual = knows_manual };
    if (*cmd == '$') {
        const char *start = cmd + strspn(cmd, "$ \t");
        size_t n = MIN(strcspn(start, "\r\n"), len - (size_t)(start - cmd));
        char *comment;

        if (n >= sizeof(line)) {
            result.output = "error: the command line is too long";
            result.failed = true;
            return result;
        }
        memcpy(line, start, n);
        line[n] = '\0';
        comment = strstr(line, " #");
        if (comment != NULL) {
            *comment = '\0';
        }
        command_input.body = start + n;
        command_input.len = len - (size_t)(start + n - cmd);
    }

    entry = find_allowed(line);
    shell_backend_dummy_clear_output(sh);
    ret = shell_execute_cmd(sh, entry != NULL ? line : "unknown");
    result.refused = ret == -ECANCELED;
    result.failed = ret < 0 && !result.refused;
    result.changed = ret == 0 && entry->changes;
    /* The shell itself also returns -EINVAL for a wrong number of arguments */
    result.output = output(sh, result.failed, ret == -EINVAL ? line : NULL);
    return result;
}
