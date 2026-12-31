#include "shell.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/shell/shell.h>
#include <zephyr/shell/shell_dummy.h>
#include <zephyr/sys/util.h>

#include "board.h"
#include "commands/commands.h"
#include "devices.h"
#include "rule_list.h"

/* What the LLM may use and is told about: our own commands, and those of Zephyr with a file in llm_commands/. The build
 * makes this list, see CMakeLists.txt. The user can use every command in the firmware.
 */
static const struct llm_command {
    const char *cmd;
    const char *text; /* from the file, or empty. $ is a device for it, see devices_command_example() */
} llm_commands[] = {
#include "llm_commands.inc"
};

/* --- Finding commands --- */

static const char *line_end(const char *s)
{
    return s + strcspn(s, "\n");
}

const char *shell_find(const char *s, size_t *len)
{
    const char *end, *mark;
    size_t mark_len;

    s += strspn(s, " \t\r\n");
    while (*s == '#') {
        s = line_end(s);
        s += strspn(s, " \t\r\n");
    }
    if (*s == '\0') {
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
            if (mark_len > 0 && strncmp(line, mark, mark_len) == 0
                && strspn(line + mark_len, " \t\r") == (size_t)(end - line) - mark_len) {
                break;
            }
        }
    }
    *len = (size_t)(end - s);
    return s;
}

/* --- Running them --- */

struct command_input command_input;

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

static bool exists(const char *line)
{
    TYPE_SECTION_FOREACH(const union shell_cmd_entry, shell_root_cmds, cmd) {
        if (matches(line, cmd->entry->syntax)) {
            return true;
        }
    }
    return false;
}

/* NULL if the LLM may not use it, or if it is not in the firmware */
static const struct llm_command *find_llm_command(const char *line)
{
    for (size_t i = 0; i < ARRAY_SIZE(llm_commands); i++) {
        if (matches(line, llm_commands[i].cmd) && exists(line)) {
            return &llm_commands[i];
        }
    }
    return NULL;
}

/* Adds the text about a command to s, which has room for cap bytes */
static void add_text(char *s, size_t cap, const struct llm_command *command)
{
    char example[48] = "$";
    size_t n = strlen(s);

    if (command->text[0] == '\0') {
        return;
    }
    devices_command_example(command->cmd, example, sizeof(example));
    n += (size_t)snprintf(s + n, cap - n, "\n");
    for (const char *c = command->text; *c != '\0' && n < cap; c++) {
        n += (size_t)snprintf(s + n, cap - n, *c == '$' ? "%s" : "%.1s", *c == '$' ? example : c);
    }
    for (n = strlen(s); n > 0 && s[n - 1] == '\n'; n--) {
        s[n - 1] = '\0';
    }
}

bool shell_is_command(const char *s)
{
    char line[32];

    s += strspn(s, "$ \t");
    snprintf(line, sizeof(line), "%.*s", (int)strcspn(s, "\r\n"), s);
    return find_llm_command(line) != NULL;
}

/* What the shell printed, without \r and empty lines around it */
static char *output(const struct shell *sh, bool failed)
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
        s[n + sizeof(prefix) - 1] = '\0';
    }
    if (s[0] == '\0') {
        strcpy(s, "ok");
    }
    return s;
}

void shell_describe(struct mj_out *out)
{
    const struct shell *sh = shell_backend_dummy_get_ptr();
    char line[32];

    for (size_t i = 0; i < ARRAY_SIZE(llm_commands); i++) {
        char *s;

        if (!exists(llm_commands[i].cmd)) {
            continue;
        }
        snprintf(line, sizeof(line), "%s -h", llm_commands[i].cmd);
        shell_backend_dummy_clear_output(sh);
        shell_execute_cmd(sh, line);
        s = output(sh, false);
        add_text(s, CONFIG_SHELL_BACKEND_DUMMY_BUF_SIZE, &llm_commands[i]);
        mj_text(out, s);
        mj_text(out, "\n");
    }
}

static struct shell_result run(const char *cmd, size_t len, bool knows_manual)
{
    const struct shell *sh = shell_backend_dummy_get_ptr();
    const char *start = cmd + strspn(cmd, "$ \t"); /* some write the prompt as well */
    size_t n = MIN(strcspn(start, "\r\n"), len - (size_t)(start - cmd));
    char line[CONFIG_SHELL_CMD_BUFF_SIZE];
    struct shell_result result = { 0 };
    const struct llm_command *command;
    char *comment, *out;
    int ret;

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
    if (!exists(line)) {
        static char error[96];

        snprintf(error, sizeof(error), "error: '%.40s' is not an available command, see help", line);
        result.output = error;
        result.failed = true;
        return result;
    }
    command_input = (struct command_input){
        .line = line,
        .body = start + n,
        .len = len - (size_t)(start + n - cmd),
        .knows_manual = knows_manual,
    };
    rule_list_forget_finished();
    shell_backend_dummy_clear_output(sh);
    ret = shell_execute_cmd(sh, line);
    result.failed = ret < 0;
    result.temporary = ret == -EIO;
    out = output(sh, result.failed);
    result.output = out;
    command = find_llm_command(line);
    if (command != NULL && (ret == SHELL_CMD_HELP_PRINTED || ret == -EINVAL)) { /* wrong number of arguments */
        add_text(out, CONFIG_SHELL_BACKEND_DUMMY_BUF_SIZE, command);
    }
    return result;
}

struct shell_result shell_run(const char *cmd, size_t len)
{
    return run(cmd, len, true);
}

struct shell_result shell_run_llm(const char *cmd, size_t len, bool knows_manual)
{
    static char error[256];
    size_t n;

    if (shell_is_command(cmd)) {
        return run(cmd, len, knows_manual);
    }
    n = (size_t)snprintf(error, sizeof(error), "error: '%.*s' is not an available command, only", (int)MIN(strcspn(cmd, "\r\n"), 40), cmd);
    for (size_t i = 0; i < ARRAY_SIZE(llm_commands) && n < sizeof(error); i++) {
        if (exists(llm_commands[i].cmd)) {
            n += (size_t)snprintf(error + n, sizeof(error) - n, " %s", llm_commands[i].cmd);
        }
    }
    return (struct shell_result){ .output = error, .failed = true };
}
