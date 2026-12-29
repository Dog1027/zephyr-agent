#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "boot_list.h"
#include "commands.h"
#include "console.h"
#include "programs.h"
#include "runtime.h"
#include "shell.h"

void command_print_boot_list(const struct shell *sh)
{
    unsigned int n = 1;

    for (const char *line = boot_list(); *line != '\0'; line = strchr(line, '\n') + 1) {
        shell_print(sh, "%u: %.*s", n++, (int)strcspn(line, "\n"), line);
    }
}

static int cmd_boot(const struct shell *sh, size_t argc, char **argv)
{
    if (argc > 1) {
        shell_print(sh, "error: '%s' must be add or rm", argv[1]);
        return -EINVAL;
    }
    if (boot_list()[0] == '\0') {
        shell_print(sh, "nothing runs at boot");
    }
    command_print_boot_list(sh);
    return SHELL_CMD_HELP_PRINTED;
}

static bool has_word(const char *line, const char *word)
{
    size_t len = strlen(word);

    for (const char *s = line; (s = strstr(s, word)) != NULL; s += len) {
        if ((s == line || s[-1] == ' ') && (s[len] == '\0' || s[len] == ' ')) {
            return true;
        }
    }
    return false;
}

/* At boot, nobody is asked. So ask now for everything that would need it: programs, and pins with
 * confirm.
 */
static bool user_agrees(const struct shell *sh, const char *command)
{
    bool ask = false;

    for (size_t i = 0; i < NUM_PINS; i++) {
        ask |= pins[i].confirm && has_word(command, pins[i].name);
    }
    for (size_t i = 0; programs_name(i) != NULL; i++) {
        ask |= has_word(command, programs_name(i));
    }
    if (!ask) {
        return true;
    }
    printk("At every boot, this will run without asking: %s\n", command);
    if (!console_confirm("Add it?")) {
        shell_print(sh, "The user refused.");
        return false;
    }
    return true;
}

/* Something that is started must be running before, so that the command is known to work and need
 * not be written again.
 */
static bool starts_a_job(const char *command)
{
    static const char *const words[] = { "blink", "rule", "notify", "input", "start" };

    for (size_t i = 0; i < ARRAY_SIZE(words); i++) {
        if (has_word(command, words[i])) {
            return true;
        }
    }
    return false;
}

/* argv[1] is the rest of the line: the name of a job, or a command */
static int cmd_add(const struct shell *sh, size_t argc, char **argv)
{
    const char *command = argc > 1 ? argv[1] + strspn(argv[1], " \t") : "";
    const char *of_job;
    size_t len = strlen(command);
    int ret;

    while (len > 0 && command[len - 1] == ' ') {
        argv[1][(command - argv[1]) + --len] = '\0';
    }
    of_job = command_of_job(command);
    if (of_job != NULL) {
        command = of_job;
    }
    else if (strchr(command, ' ') == NULL || starts_a_job(command)) {
        shell_print(sh, "error: start it first, and when it is running, use boot add with its name, such as led_rule. "
                        "See status for the names");
        return -EINVAL;
    }
    else if (!shell_is_command(command) || has_word(command, "boot") || has_word(command, "load")) {
        shell_print(sh, "error: '%s' cannot run at boot", command);
        return -EINVAL;
    }
    if (strlen(command) > COMMAND_MAX_BOOT) {
        shell_print(sh, "error: the command is longer than %d bytes", COMMAND_MAX_BOOT);
        return -EINVAL;
    }
    if (!user_agrees(sh, command)) {
        return -ECANCELED;
    }
    ret = boot_list_add(command);
    if (ret == -ENOSPC) {
        shell_print(sh, "error: the boot list is full, remove something with boot rm");
        return ret;
    }
    if (ret != 0) {
        shell_print(sh, "error: cannot write to the flash (%d)", ret);
        return ret;
    }
    shell_print(sh, "ok: this runs at every boot: %s", command);
    for (size_t i = 0; programs_name(i) != NULL; i++) {
        if (has_word(command, programs_name(i)) && programs_state(programs_name(i)) != PROGRAM_SAVED) {
            shell_print(sh, "The program %s is not saved, so it would be missing then: also run save %s",
                programs_name(i), programs_name(i));
        }
    }
    return 0;
}

static int cmd_rm(const struct shell *sh, size_t argc, char **argv)
{
    int ret = boot_list_remove(strtoul(argv[1], NULL, 10));

    if (ret == -ENOENT) {
        shell_print(sh, "error: there is no line %s. There are:", argv[1]);
        cmd_boot(sh, 1, argv);
    }
    else if (ret != 0) {
        shell_print(sh, "error: cannot write to the flash (%d)", ret);
    }
    else {
        shell_print(sh, "ok: removed. What is running goes on");
    }
    return ret;
}

SHELL_STATIC_SUBCMD_SET_CREATE(boot_commands,
    SHELL_CMD_ARG(add, NULL, "boot add NAME", cmd_add, 1, SHELL_OPT_ARG_RAW),
    SHELL_CMD_ARG(rm, NULL, "boot rm LINE", cmd_rm, 2, 0),
    SHELL_SUBCMD_SET_END);
SHELL_CMD_ARG_REGISTER(boot, &boot_commands, "what runs at every boot", cmd_boot, 1, 1);
