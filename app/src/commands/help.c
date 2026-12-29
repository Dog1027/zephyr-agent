#include <errno.h>
#include <string.h>

#include "calls.h"
#include "commands.h"
#include "isa.h"

void command_print_manual(const struct shell *sh)
{
    shell_print(sh, COMMAND_MANUAL_TITLE);
    shell_print(sh, "The first line is .func name. load only loads the program. Then run it: call NAME runs it "
                    "once, and with rule RULE every 1 do call NAME, it runs every second. Each run must reach ret. To "
                    "return a number, only store it: sw t0, ctx.s0. After call, you get s0-s7 as decimal numbers; there "
                    "is no screen and nothing to print or convert. The numbers in call NAME NUMBER... are in ctx.s0, "
                    "ctx.s1, ... at first.");
    shell_fprintf(sh, SHELL_NORMAL, "%s", isa_manual);
    for (size_t i = 0; i < NUM_CALLS; i++) {
        shell_print(sh, "call %s - %s", calls[i].name, calls[i].help);
    }
    shell_print(sh, "Not needed for a calculation with call: a program in a rule can provide its result to the conditions "
                    "of rules. Add the line .out NAME after .func and store it with sw t0, ctx.NAME. Leave the limits to "
                    "the rules. If reading a device fails, use fail.");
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

static const char rules[] =
    "CONDITION: INPUT -gt|-ge|-lt|-le|-eq|-ne NUMBER, or PIN on|off, joined with and / or. INPUT is temp, a pin, a value of "
    "input, or clock: rule night when clock -ge 22:00 or clock -lt 06:00 do pin led on else pin led off. After it, for SECONDS: it must be true for so long.\n"
    "ACTIONS, separated by ;: pin PIN on|off|toggle / pin PIN blink MS / sleep SECONDS / notify TEXT (tells the user) / call "
    "PROGRAM / call FUNCTION NUMBER...\n"
    "SECONDS can also be 500ms, 10m or 2h. At fixed times: rule bell at 08:00,12:30 mon-fri do ACTIONS\n"
    "They run once each time CONDITION gets true, not again and again while it is. Without else, they are finished "
    "even if it is no longer true, and start again when it gets true again.\n"
    "Several cases, the first true one counts: rule heat when temp -gt 60 do pin led on else when temp -gt 45 do pin led "
    "blink 200 else pin led off\n"
    "Another limit for the way back: rule cool when temp -gt 40 for 10 do pin led on until temp -lt 35 for 5 do pin led off\n"
    "On and off with a button: rule lamp when button on do pin led toggle\n"
    "Several rules may use the same pin: the last action counts. The same NAME replaces a rule.";

static int cmd_help(const struct shell *sh, size_t argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "rule") == 0) {
        shell_print(sh, "%s", rules);
        return SHELL_CMD_HELP_PRINTED;
    }
    command_print_list(sh);
    return SHELL_CMD_HELP_PRINTED;
}
SHELL_CMD_ARG_REGISTER(help, NULL, "help", cmd_help, 1, 1);
