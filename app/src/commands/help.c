#include <errno.h>
#include <string.h>

#include "calls.h"
#include "commands.h"
#include "isa.h"

void command_print_manual(const struct shell *sh)
{
    shell_print(sh, COMMAND_MANUAL_TITLE);
    shell_print(sh, "The first line is .func name. load only loads the program. Then run it: call NAME runs it "
                    "once, start NAME MS runs it every MS milliseconds, a multiple of 10, until stop NAME. Each run "
                    "must reach ret. To return a number from call, only store it: sw t0, ctx.s0. You get s0-s7 as "
                    "decimal numbers; there is no screen and nothing to print or convert. The numbers in call NAME "
                    "NUMBER... are in ctx.s0, ctx.s1, ... at first.");
    shell_fprintf(sh, SHELL_NORMAL, "%s", isa_manual);
    for (size_t i = 0; i < NUM_CALLS; i++) {
        shell_print(sh, "call %s - %s", calls[i].name, calls[i].help);
    }
    shell_print(sh, "Not needed for a calculation with call: a program that is run with start can provide its result to "
                    "rule and notify. Add the line .out NAME after .func and store it with sw t0, ctx.NAME. Leave the "
                    "limits to rule and notify. If reading a device fails, use fail.");
    shell_print(sh, "%s", isa_example);
    /* Without this, LLMs take the example for their own program and say that it is loaded */
    shell_print(sh, "\nThis was only the manual: nothing is loaded yet. Next, call the tool shell with your "
                    "own program as the command, and run it in the next line:\nload <<EOF\n.func name\n...\nEOF\ncall name");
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
