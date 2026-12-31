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

/* Every command in the firmware can be used: which ones of Zephyr there are is decided by its CONFIG_ options.
 * What a command does and how it is written is told by itself, see COMMAND -h.
 *
 * The LLM is told the whole help of these at once, in this order, and of all others only the first line. A new command
 * need not be here.
 */
static const struct described {
    const char *cmd;
    /* Optional, for a command of Zephyr: what its help does not say. $ is a device for it, see
     * devices_command_example(); without one, the command is of no use and not described.
     */
    const char *note;
} described[] = {
    { "status" },
    { "led", "Switches an output right now. DEVICE and LED are not its name but a device and a number: copy the command "
        "from the list of what is connected, for example led on $. "
        "They can only be on or off. To blink, or for anything that goes on: a rule, for example rule create blink "
        "after 0 do pin led blink 500. In rules, outputs have names instead of numbers" },
    { "gpio", "Any pin by its GPIO number, if the user names one that is not in the list of what is connected. First "
        "configure it: gpio conf $ 4 o for an output, i for an input, iu for an input with pull-up. Then gpio set "
        "$ 4 1 switches it on, gpio get $ 4 reads it. Pins in the list are already configured, never use conf for "
        "them. Rules cannot use other pins than those in the list" },
    { "rule" },
    { "function" },
    { "memory" },
    { "i2c", "The bus is $. All numbers are hexadecimal, with or without 0x, also in the output. "
        "Example: i2c read $ 50 40 2 reads 2 bytes from register 40 on of the device with the address 50. "
        "If it prints 01 2c, that is 0x012c = 300 if the high byte is first. i2c scan $ prints a table: a number in "
        "it is the address of a device, -- is nothing" },
};

/* These never change the board. Of all others it is assumed. */
static const char *const only_read[] = { "help", "status", "rule list", "rule manual", "function list", "function manual",
    "memory list" };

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

static const struct described *find_described(const char *line)
{
    for (size_t i = 0; i < ARRAY_SIZE(described); i++) {
        if (matches(line, described[i].cmd)) {
            return &described[i];
        }
    }
    return NULL;
}

/* NULL if there is none */
static const char *find_note(const char *line)
{
    static char note[640];
    const struct described *entry = find_described(line);
    char example[48];
    size_t n = 0;

    if (entry == NULL || entry->note == NULL || !devices_command_example(entry->cmd, example, sizeof(example))) {
        return NULL;
    }
    for (const char *s = entry->note; *s != '\0' && n < sizeof(note); s++) {
        n += (size_t)snprintf(note + n, sizeof(note) - n, *s == '$' ? "%s" : "%.1s", *s == '$' ? example : s);
    }
    return note;
}

static bool changes_board(const char *line)
{
    for (size_t i = 0; i < ARRAY_SIZE(only_read); i++) {
        if (matches(line, only_read[i])) {
            return false;
        }
    }
    return true;
}

bool shell_is_command(const char *s)
{
    char line[32];

    s += strspn(s, "$ \t");
    snprintf(line, sizeof(line), "%.*s", (int)strcspn(s, "\r\n"), s);
    return exists(line);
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

/* For example "dac - DAC shell commands" */
static void describe_shortly(struct mj_out *out, const struct shell_static_entry *cmd)
{
    const char *help = shell_help_is_structured(cmd->help) ? ((const struct shell_cmd_help *)cmd->help)->description : cmd->help;
    char line[128];

    help = help != NULL ? help : "";
    snprintf(line, sizeof(line), "%s - %.*s\n", cmd->syntax, (int)MIN(strcspn(help, "\r\n"), 80), help);
    mj_text(out, line);
}

void shell_describe(struct mj_out *out)
{
    const struct shell *sh = shell_backend_dummy_get_ptr();
    char line[24];

    for (size_t i = 0; i < ARRAY_SIZE(described); i++) {
        const char *note = find_note(described[i].cmd);

        if (!exists(described[i].cmd) || (described[i].note != NULL && note == NULL)) {
            continue;
        }
        snprintf(line, sizeof(line), "%s -h", described[i].cmd);
        shell_backend_dummy_clear_output(sh);
        shell_execute_cmd(sh, line);
        mj_text(out, output(sh, false));
        mj_text(out, "\n");
        if (note != NULL) {
            mj_text(out, note);
            mj_text(out, "\n");
        }
    }
    TYPE_SECTION_FOREACH(const union shell_cmd_entry, shell_root_cmds, cmd) {
        if (find_described(cmd->entry->syntax) == NULL && strcmp(cmd->entry->syntax, "help") != 0) {
            describe_shortly(out, cmd->entry);
        }
    }
    mj_text(out, "help - lists all commands, also those of Zephyr that are not described here. For how to use one: "
        "COMMAND -h\n");
}

struct shell_result shell_run(const char *cmd, size_t len, bool knows_manual)
{
    const struct shell *sh = shell_backend_dummy_get_ptr();
    const char *start = cmd + strspn(cmd, "$ \t"); /* some write the prompt as well */
    size_t n = MIN(strcspn(start, "\r\n"), len - (size_t)(start - cmd));
    char line[CONFIG_SHELL_CMD_BUFF_SIZE];
    struct shell_result result = { 0 };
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
    result.refused = ret == -ECANCELED;
    result.failed = ret < 0 && !result.refused;
    result.temporary = ret == -EIO;
    result.changed = ret == 0 && changes_board(line);
    out = output(sh, result.failed);
    result.output = out;
    note = find_note(line);
    if (note != NULL && (ret == SHELL_CMD_HELP_PRINTED || ret == -EINVAL)) { /* wrong number of arguments */
        n = strlen(out);
        snprintf(out + n, CONFIG_SHELL_BACKEND_DUMMY_BUF_SIZE - n, "\n%s", note);
    }
    return result;
}
