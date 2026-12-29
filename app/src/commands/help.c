#include <string.h>

#include "commands.h"
#include "isa.h"

void command_print_manual(const struct shell *sh)
{
    shell_print(sh, COMMAND_MANUAL_TITLE);
    shell_print(sh, "The first line is .func name, the second line is .period ms, which is a multiple "
                    "of 10. The function is called once per period and must run to ret.");
    shell_print(sh, "%s%s", isa_manual, isa_example);
}

static int cmd_help(const struct shell *sh, size_t argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "asm") == 0) {
        command_print_manual(sh);
    }
    else {
        command_print_list(sh);
    }
    return SHELL_CMD_HELP_PRINTED;
}
SHELL_CMD_ARG_REGISTER(help, NULL, "help, or help asm", cmd_help, 1, 1);
