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

/* The only check, and the same for all commands: what does not start with one of these is not run.
 * The first line that fits counts. A command of Zephyr is allowed with all its subcommands, so that
 * its help is right. What the LLM should know about it is text here, not code.
 * What a command does and how it is written is told by itself, see COMMAND -h.
 */
static const struct allowed {
    const char *cmd; /* first word or words */
    bool changes; /* the board, if it succeeds. For a command of Zephyr, always true: its subcommands are not listed. */
    /* A command of Zephyr: what its help does not say, for the LLM. $ is a device that it may use. It is
     * only available if the node agent has one, see devices_check_command().
     */
    const char *zephyr;
} allowed[] = {
    { "help" },
    { "status" },
    { "led", true, "Switches an output right now. DEVICE and LED are not its name but a device and a number: copy the command "
        "from the list of what is connected, for example led on $. "
        "They can only be on or off. To blink, or for anything that goes on: a rule, for example rule create blink "
        "after 0 do pin led blink 500. In rules, outputs have names instead of numbers" },
    { "gpio", true, "Any pin by its GPIO number, if the user names one that is not in the list of what is connected. First "
        "configure it: gpio conf $ 4 o for an output, i for an input, iu for an input with pull-up. Then gpio set "
        "$ 4 1 switches it on, gpio get $ 4 reads it. Pins in the list are already configured, never use conf for "
        "them. Rules cannot use other pins than those in the list" },
    { "rule list" },
    { "rule manual" },
    { "rule", true },
    { "function list" },
    { "function manual" },
    { "function", true },
    { "memory list" },
    { "memory", true },
    { "i2c", true, "The bus is $. All numbers are hexadecimal, with or without 0x, also in the output. "
        "Example: i2c read $ 50 40 2 reads 2 bytes from register 40 on of the device with the address 50. "
        "If it prints 01 2c, that is 0x012c = 300 if the high byte is first. i2c scan $ prints a table: a number in "
        "it is the address of a device, -- is nothing" },
};

/* Whose help the LLM is told at once. It finds the others with help. */
static const char *const described[] = { "status", "led", "gpio", "rule", "function", "memory", "i2c" };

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
        char example[48];

        if (matches(line, allowed[i].cmd)
            && (allowed[i].zephyr == NULL || devices_command_example(allowed[i].cmd, example, sizeof(example)))) {
            return &allowed[i];
        }
    }
    return NULL;
}

/* NULL if it is not a command of Zephyr */
static const char *find_note(const char *line)
{
    static char note[640];
    const struct allowed *entry = find_allowed(line);
    char example[48];
    size_t n = 0;

    if (entry == NULL || entry->zephyr == NULL) {
        return NULL;
    }
    devices_command_example(entry->cmd, example, sizeof(example));
    for (const char *s = entry->zephyr; *s != '\0' && n < sizeof(note); s++) {
        n += (size_t)snprintf(note + n, sizeof(note) - n, *s == '$' ? "%s" : "%.1s", *s == '$' ? example : s);
    }
    return note;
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
        if (n > 0 && n < sizeof(words) && matches(allowed[i].cmd, words) && allowed[i].zephyr == NULL) {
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
        if (find_allowed(line) == NULL) {
            continue;
        }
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

/* Several commands of Zephyr do not check for negative numbers, and write behind their buffer */
static bool has_negative_number(const char *line)
{
    for (const char *s = strchr(line, '-'); s != NULL; s = strchr(s + 1, '-')) {
        if (s[1] >= '0' && s[1] <= '9') {
            return true;
        }
    }
    return false;
}

struct shell_result shell_run(const char *cmd, size_t len, bool knows_manual)
{
    const struct shell *sh = shell_backend_dummy_get_ptr();
    const char *start = cmd + strspn(cmd, "$ \t"); /* some write the prompt as well */
    size_t n = MIN(strcspn(start, "\r\n"), len - (size_t)(start - cmd));
    char line[CONFIG_SHELL_CMD_BUFF_SIZE];
    struct shell_result result = { 0 };
    const struct allowed *entry;
    const char *note;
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
    note = find_note(line);
    if (note != NULL && has_negative_number(line)) {
        result.output = "error: negative numbers are not possible here";
        result.failed = true;
        return result;
    }
    if (note != NULL) {
        static char error[256];
        uint32_t gpios;

        if (!devices_check_command(line, &gpios, error, sizeof(error))) {
            result.output = error;
            result.failed = true;
            return result;
        }
        if (!command_ask_pins(gpios)) {
            result.output = COMMAND_REFUSED;
            result.refused = true;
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
    if (note != NULL && (ret == SHELL_CMD_HELP_PRINTED || ret == -EINVAL)) { /* wrong number of arguments */
        n = strlen(out);
        snprintf(out + n, CONFIG_SHELL_BACKEND_DUMMY_BUF_SIZE - n, "\n%s", note);
    }
    return result;
}
