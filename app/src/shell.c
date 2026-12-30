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

/* The only check, and the same for all commands: what is not listed here is not run. See
 * commands/commands.h for how to add a command.
 */
static const struct allowed {
    const char *cmd; /* first word or words */
    const char *args;
    const char *help; /* NULL: only for what does not start with one of its subcommands, see the command */
    bool changes; /* the board, if it succeeds */
    /* Not told to the LLM, but it may use them: with several for the same thing, it often takes the
     * wrong one
     */
    bool for_user;
} allowed[] = {
    { "status", "", "inputs, pins, rules and functions" },
    { "pin", "PIN on|off|toggle", "switch an output pin once, right now", true },
    { "pin", "PIN blink MS", "flash: toggle the pin every MS milliseconds until it is switched again, so blink 500 "
        "flashes once per second. It never ends by itself: for a number of pulses or for microseconds, write a "
        "function", true },
    { "rule create", "NAME when CONDITION [for SECONDS] do ACTIONS [else ACTIONS]", "from now on, each time CONDITION "
        "gets true. ACTIONS are pin PIN on|off|toggle, pin PIN blink MS, sleep SECONDS, notify TEXT (a message to the "
        "user) and call, "
        "separated by ;. Examples: rule create fan when temp -gt 40 and button off for 10 do pin led on else pin led "
        "off. With another limit for off: rule create warm when temp -gt 45 do pin led on else when temp -lt 42 do "
        "pin led off. From one time to "
        "another: rule create night when clock -ge 22:00 or clock -lt 06:00 do pin led on else pin led off. for "
        "means: only after CONDITION was true for so long. To switch something on for some time, use sleep: rule "
        "create door when button on do pin "
        "led on; sleep 5; pin led off", true },
    { "rule create", "NAME every SECONDS do ACTIONS", "from now on, again and again, for example: rule create flash "
        "every 10 do pin led on; sleep 2; pin led off", true },
    { "rule create", "NAME at HH:MM [once|DAYS] do ACTIONS", "at a time of the day. Every day, only once, or on some "
        "days, for example: rule create water at 07:00 mon,wed,fri do pin led on; sleep 30; pin led off, or: rule "
        "create lunch at 12:00 once do notify time "
        "for lunch", true },
    { "rule create", "NAME after SECONDS do ACTIONS", "only once, for everything that is to happen in some time, for "
        "example in 10 minutes: rule create bye after 10m do pin led off. What is to happen now is not part of the "
        "rule: do it with a command first", true },
    { "rule test", "NAME when|every|at|after ... do ACTIONS", "only if the user wants to test or try a rule: the same "
        "as rule create, but it is gone after a restart", true },
    { "rule rm", "NAME", "end and delete a rule, its pins are switched off", true },
    { "rule list", "", "all rules. The LLM is told them with every message", false, true },
    { "rule", "create|test|rm|list ...", NULL, true, true },
    { "help rule", "", "all ACTIONS and more about rules: several cases, another limit for the way back" },
#ifdef BOARD_I2C
    { "input", "NAME i2c_read DEVICE REGISTER BYTES", "only for a rule about an I2C device whose address and register "
        "the user gave, before the rule: from now on, read it every second and provide the number as NAME for "
        "conditions. Instead of i2c_read, also a function of yours or i2c_direct_read DEVICE SKIP BYTES", true },
#else
    { "input", "NAME FUNCTION NUMBER...", "provide a value for conditions, read every second", true, true },
#endif
    { "sleep", "SECONDS", "wait, up to 60 seconds" },
    { "function load", "<<EOF", "only for calculations and very fast signals: load the assembly function in the next "
        "lines, up to EOF. It only runs with function call, or with call in a rule", true },
    { "function call", "NAME [NUMBER...]", "run a loaded function or one of the firmware once. Numbers are decimal, or "
        "hexadecimal with 0x. Of the firmware: see help function", true },
    { "function save", "NAME", "only if the user asks: keep a loaded function over a restart. Those that rules call "
        "are kept anyway", true },
    { "function rm", "NAME", "delete a loaded function", true },
    { "function list", "", "all functions", false, true },
    { "function", "load|call|save|rm|list ...", NULL, true, true },
    { "memory create", "NAME TEXT", "only if the user asks you to remember something: keep TEXT for later "
        "conversations, in one line. Replaces what has the same NAME", true },
    { "memory rm", "NAME", "forget it", true },
    { "memory list", "", "everything that is remembered. The LLM is told it with every message", false, true },
    { "memory", "create|rm|list ...", NULL, true, true },
    { "help function", "", "the assembly manual, read it before function load" },
    { "help", "[COMMAND]", "this list, or only what is about COMMAND" },
#ifdef BOARD_I2C
    /* Of Zephyr. Not told to the LLM: small ones misread the table of scan, and convert the bytes wrongly. */
    { "i2c scan", BOARD_I2C_NAME, "a table of the addresses that answer", false, true },
    { "i2c read", BOARD_I2C_NAME " ADDR REG [COUNT]", "read COUNT bytes from register REG on. In all i2c commands, all "
        "numbers are hexadecimal, with or without 0x", false, true },
    { "i2c write", BOARD_I2C_NAME " ADDR REG [BYTE...]", "write every BYTE to register REG on, there is no COUNT. For "
        "devices with 16-bit commands, REG is the command, for example 2400", true, true },
    { "i2c direct_read", BOARD_I2C_NAME " ADDR [COUNT]", "read without sending a register first, for example the "
        "answer to a command", false, true },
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

void shell_describe(struct mj_out *out)
{
    for (size_t i = 0; i < ARRAY_SIZE(allowed); i++) {
        if (allowed[i].for_user) {
            continue;
        }
        mj_text(out, allowed[i].cmd);
        mj_text(out, " ");
        mj_text(out, allowed[i].args);
        mj_text(out, " - ");
        mj_text(out, allowed[i].help);
        mj_text(out, "\n");
    }
}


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

size_t command_print_list(const struct shell *sh, const char *name)
{
    size_t n = 0;

    for (size_t i = 0; i < ARRAY_SIZE(allowed); i++) {
        if (allowed[i].help != NULL && (name == NULL || matches(allowed[i].cmd, name))) {
            shell_print(sh, "%s %s - %s", allowed[i].cmd, allowed[i].args, allowed[i].help);
            n++;
        }
    }
    return n;
}

/* For a command that needs arguments, but has none */
static int cmd_usage(const struct shell *sh, size_t argc, char **argv)
{
    for (size_t i = 0; i < ARRAY_SIZE(allowed); i++) {
        if (allowed[i].help != NULL && matches(allowed[i].cmd, command_input.name)) {
            shell_print(sh, "%s%s%s", allowed[i].cmd, allowed[i].args[0] != '\0' ? " " : "", allowed[i].args);
        }
    }
    shell_print(sh, "More about it: help %s", command_input.name);
    return SHELL_CMD_HELP_PRINTED;
}

/* This and unknown are not in the list above, so only shell_run() can use them */
SHELL_CMD_REGISTER(usage, NULL, NULL, cmd_usage);

static int cmd_unknown(const struct shell *sh, size_t argc, char **argv)
{
    const char *name = command_input.name;
    bool found = false;

    /* The most likely mistake: without the first word */
    for (size_t i = 0; i < ARRAY_SIZE(allowed); i++) {
        const char *second = strchr(allowed[i].cmd, ' ');

        if (second != NULL && strcmp(second + 1, name) == 0 && !allowed[i].for_user) {
            if (!found) {
                shell_print(sh, "error: %s: command not found. Did you mean:", name);
            }
            shell_print(sh, "%s %s", allowed[i].cmd, allowed[i].args);
            found = true;
        }
    }
    if (!found) {
        shell_print(sh, "error: %s: command not found. This is not Linux, there are only:", name);
        command_print_list(sh, NULL);
    }
    return -ENOEXEC;
}

SHELL_CMD_REGISTER(unknown, NULL, NULL, cmd_unknown);

static const struct allowed *find_allowed(const char *line)
{
    for (size_t i = 0; i < ARRAY_SIZE(allowed); i++) {
        if (matches(line, allowed[i].cmd)) {
            return &allowed[i];
        }
    }
    return NULL;
}

/* Whether line is a single word that means nothing without more */
static bool needs_arguments(const char *line)
{
    size_t word = strcspn(line, " \t");
    bool found = false;

    if (line[word + strspn(line + word, " \t")] != '\0') {
        return false;
    }
    for (size_t i = 0; i < ARRAY_SIZE(allowed); i++) {
        if (matches(line, allowed[i].cmd) && (allowed[i].args[0] == '\0' || allowed[i].args[0] == '[')) {
            return false;
        }
        found |= matches(allowed[i].cmd, command_input.name);
    }
    return found;
}

bool shell_is_command(const char *s)
{
    char line[32];

    s += strspn(s, "$ \t");
    snprintf(line, sizeof(line), "%.*s", (int)strcspn(s, "\r\n"), s);
    return find_allowed(line) != NULL;
}

/* What the shell printed, without \r and empty lines around it. With usage_of, followed by the
 * usage of this command.
 */
static const char *output(const struct shell *sh, bool failed, const char *usage_of)
{
    static const size_t cap = CONFIG_SHELL_BACKEND_DUMMY_BUF_SIZE;
    static const char prefix[] = "error: ";
    size_t len, n = 0;
    bool found = false;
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
        if (n < cap && matches(usage_of, allowed[i].cmd) && (allowed[i].help != NULL || !found)) {
            found = true;
            n += snprintf(s + n, cap - n, "\nusage: %s %s", allowed[i].cmd, allowed[i].args);
        }
    }
    return s[0] != '\0' ? s : "ok";
}

struct shell_result shell_run(const char *cmd, size_t len, bool knows_manual)
{
    const struct shell *sh = shell_backend_dummy_get_ptr();
    const char *start = cmd + strspn(cmd, "$ \t"); /* some write the prompt as well */
    size_t n = MIN(strcspn(start, "\r\n"), len - (size_t)(start - cmd));
    char line[CONFIG_SHELL_CMD_BUFF_SIZE];
    struct shell_result result = { 0 };
    const struct allowed *entry;
    char *comment;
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
    /* Zephyr does not check for a negative COUNT, and would write behind its buffer */
    if (matches(line, "i2c") && strchr(line, '-') != NULL) {
        result.output = "error: the numbers for i2c cannot be negative";
        result.failed = true;
        return result;
    }
    command_input = (struct command_input){
        .line = line,
        .body = start + n,
        .len = len - (size_t)(start + n - cmd),
        .knows_manual = knows_manual,
    };
    snprintf(command_input.name, sizeof(command_input.name), "%.*s", (int)strcspn(line, " \t"), line);
    entry = find_allowed(line);
    rule_list_forget_finished();
    shell_backend_dummy_clear_output(sh);
    ret = shell_execute_cmd(sh, needs_arguments(line) ? "usage" : entry != NULL ? line : "unknown");
    result.refused = ret == -ECANCELED;
    result.failed = ret < 0 && !result.refused;
    result.temporary = ret == -EIO;
    result.changed = ret == 0 && entry->changes;
    /* The shell itself also returns -EINVAL for a wrong number of arguments. -ENODEV: without the bus. */
    result.output = output(sh, result.failed, ret == -EINVAL || ret == -ENODEV ? line : NULL);
    return result;
}
