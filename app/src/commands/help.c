#include <errno.h>
#include <string.h>

#include "calls.h"
#include "commands.h"
#include "isa.h"

void command_print_manual(const struct shell *sh)
{
    shell_print(sh, COMMAND_MANUAL_TITLE);
    shell_print(sh, "The first line is .func name. Without .period, the program runs exactly once, right "
                    "now: for reading, calculating or trying something. To return a number, only store "
                    "it: sw t0, ctx.s0. You get s0-s7 as decimal numbers; there is no screen and "
                    "nothing to print or convert. For permanent behaviour, the second line is .period ms, a multiple of "
                    "10: then it is called again and again, once per period. It must run to ret. Only such a "
                    "permanent program can provide a value to rule and notify, if the command input is not enough "
                    "because the value must be calculated: add the line .out NAME after .period and store it with "
                    "sw t0, ctx.NAME. Leave the limits to rule and notify. If reading fails, use fail.");
    shell_fprintf(sh, SHELL_NORMAL, "%s", isa_manual);
    for (size_t i = 0; i < NUM_CALLS; i++) {
        shell_print(sh, "call %s - %s", calls[i].name, calls[i].help);
    }
    shell_print(sh, "%s", isa_example);
    /* Without this, LLMs take the example for their own program and say that it is loaded */
    shell_print(sh, "\nThis was only the manual: nothing is loaded yet. Next, call the tool shell with your "
                    "own program as the command:\nload <<EOF\n.func name\n.period ms (only for permanent behaviour)\n...\nEOF");
}

static int cmd_man(const struct shell *sh, size_t argc, char **argv)
{
    if (strcmp(argv[1], "asm") != 0) {
        shell_print(sh, "error: no manual entry for %s", argv[1]);
        return -EINVAL;
    }
    command_print_manual(sh);
    return SHELL_CMD_HELP_PRINTED;
}
SHELL_CMD_ARG_REGISTER(man, NULL, "man asm", cmd_man, 2, 0);

static int cmd_help(const struct shell *sh, size_t argc, char **argv)
{
    command_print_list(sh);
    return SHELL_CMD_HELP_PRINTED;
}
SHELL_CMD_ARG_REGISTER(help, NULL, "help", cmd_help, 1, 1);
