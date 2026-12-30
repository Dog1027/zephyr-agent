#include "shell.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/shell/shell.h>
#include <zephyr/shell/shell_dummy.h>
#include <zephyr/sys/util.h>

#include "board.h"
#include "commands/commands.h"
#include "rule_list.h"

/* The only check, and the same for all commands: what does not start with one of these is not run.
 * The first line that fits counts. A command of Zephyr is allowed with all its subcommands, so that
 * its help is right.
 * What a command does and how it is written is told by itself, see COMMAND -h.
 */
static const struct allowed {
    const char *cmd; /* first word or words */
    bool changes; /* the board, if it succeeds */
    /* Only for commands of Zephyr, see struct command_hook */
    int (*before)(struct command_hook *hook);
    void (*after)(struct command_hook *hook, const char *output);
    const char *note; /* what its help does not say, for all its subcommands */
} allowed[] = {
    { "help" },
    { "status" },
    { "pin", true },
    { "rule list" },
    { "rule manual" },
    { "rule", true },
    { "sleep" },
    { "function list" },
    { "function manual" },
    { "function", true },
    { "memory list" },
    { "memory", true },
#ifdef BOARD_I2C
    { "i2c scan", false, command_before_i2c, command_after_i2c_scan },
    { "i2c read", false, command_before_i2c, command_after_i2c_read },
    { "i2c read_byte", false, command_before_i2c, command_after_i2c_read },
    { "i2c direct_read", false, command_before_i2c, command_after_i2c_read },
    { "i2c", true, command_before_i2c, NULL, command_note_i2c },
#endif
};

/* Whose help the LLM is told at once. It finds the others with help. */
static const char *const described[] = { "status", "pin", "rule", "sleep", "function", "memory",
#ifdef BOARD_I2C
    "i2c",
#endif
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

static const struct allowed *find_allowed(const char *line)
{
    for (size_t i = 0; i < ARRAY_SIZE(allowed); i++) {
        if (matches(line, allowed[i].cmd)) {
            return &allowed[i];
        }
    }
    return NULL;
}

static const char *find_note(const char *line)
{
    for (size_t i = 0; i < ARRAY_SIZE(allowed); i++) {
        if (allowed[i].note != NULL && matches(line, allowed[i].cmd)) {
            return allowed[i].note;
        }
    }
    return NULL;
}

/* i2c, i2c -h or i2c read -h: these only print something */
static bool asks_for_help(const char *line)
{
    char words[32];
    size_t n = strcspn(line, "-");

    if (line[n] != '\0' && strcmp(line + n, "-h") != 0 && strcmp(line + n, "--help") != 0) {
        return false;
    }
    while (n > 0 && (line[n - 1] == ' ' || line[n - 1] == '\t')) {
        n--;
    }
    snprintf(words, sizeof(words), "%.*s", (int)n, line);
    for (size_t i = 0; i < ARRAY_SIZE(allowed); i++) {
        if (n > 0 && n < sizeof(words) && matches(allowed[i].cmd, words)) {
            return true;
        }
    }
    return false;
}

bool shell_is_command(const char *s)
{
    char line[32];

    s += strspn(s, "$ \t");
    snprintf(line, sizeof(line), "%.*s", (int)strcspn(s, "\r\n"), s);
    return find_allowed(line) != NULL || asks_for_help(line);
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
    char line[24];

    for (size_t i = 0; i < ARRAY_SIZE(described); i++) {
        snprintf(line, sizeof(line), "%s -h", described[i]);
        shell_backend_dummy_clear_output(sh);
        shell_execute_cmd(sh, line);
        mj_text(out, output(sh, false));
        mj_text(out, "\n");
        if (find_note(line) != NULL) {
            mj_text(out, find_note(line));
            mj_text(out, "\n");
        }
    }
    mj_text(out, "help - lists all commands, also those of Zephyr that are not described here. For how to use one: "
        "COMMAND -h\n");
}

/* Splits words, which is changed. Quotes would make it differ from what Zephyr does, and the commands
 * with hooks do not need any.
 */
static int call_before(const struct allowed *entry, struct command_hook *hook, char *words)
{
    *hook = (struct command_hook){ 0 };
    if (strpbrk(words, "\"'\\") != NULL) {
        snprintf(hook->text, sizeof(hook->text), "error: write %s without quotes", entry->cmd);
        return -EINVAL;
    }
    for (char *s = strtok_r(words, " \t", &words); s != NULL; s = strtok_r(NULL, " \t", &words)) {
        if (hook->argc == ARRAY_SIZE(hook->argv)) {
            snprintf(hook->text, sizeof(hook->text), "error: too many arguments");
            return -EINVAL;
        }
        hook->argv[hook->argc++] = s;
    }
    return entry->before != NULL ? entry->before(hook) : 0;
}

struct shell_result shell_run(const char *cmd, size_t len, bool knows_manual)
{
    const struct shell *sh = shell_backend_dummy_get_ptr();
    const char *start = cmd + strspn(cmd, "$ \t"); /* some write the prompt as well */
    size_t n = MIN(strcspn(start, "\r\n"), len - (size_t)(start - cmd));
    char line[CONFIG_SHELL_CMD_BUFF_SIZE];
    struct shell_result result = { 0 };
    const struct allowed *entry;
    static struct command_hook hook;
    static char words[sizeof(line)];
    bool hooks;
    const char *more;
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
    entry = find_allowed(line);
    if (entry == NULL && !asks_for_help(line)) {
        static char error[96];

        snprintf(error, sizeof(error), "error: '%.40s' is not an available command, see help", line);
        result.output = error;
        result.failed = true;
        return result;
    }
    hooks = entry != NULL && (entry->before != NULL || entry->after != NULL) && !asks_for_help(line);
    if (hooks) {
        strcpy(words, line);
        ret = call_before(entry, &hook, words);
        if (ret != 0) {
            result.output = hook.text;
            result.refused = ret == -ECANCELED;
            result.failed = !result.refused;
            return result;
        }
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
    result.refused = ret == -ECANCELED;
    result.failed = ret < 0 && !result.refused;
    result.temporary = ret == -EIO;
    result.changed = ret == 0 && entry != NULL && entry->changes;
    out = output(sh, result.failed);
    result.output = out;
    more = NULL;
    if (ret == SHELL_CMD_HELP_PRINTED || ret == -EINVAL) { /* wrong number of arguments */
        more = find_note(line);
    }
    else if (hooks && ret == 0 && entry->after != NULL) {
        entry->after(&hook, out);
        more = hook.text[0] != '\0' ? hook.text : NULL;
    }
    if (more != NULL) {
        n = strlen(out);
        snprintf(out + n, CONFIG_SHELL_BACKEND_DUMMY_BUF_SIZE - n, "\n%s", more);
    }
    return result;
}
