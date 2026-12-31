/* The commands that only this firmware has, one file each.
 *
 * They are only the interface: they read the arguments, print the result, and explain errors. What they do is in the folder
 * of its part, such as rule/ and function/, which knows nothing about commands.
 *
 * To add one:
 *   1. write a file here that registers it with SHELL_CMD_ARG_REGISTER, as for any
 *      Zephyr shell
 *   2. add the file to CMakeLists.txt
 * The help text is what COMMAND -h prints and what the LLM is told: the complete command line, then
 * in a few words what it does. No % in it. Examples and advice for the LLM belong in llm/help/builtin/COMMAND.txt.
 *
 * A command prints its result for the LLM with shell_print(), errors as "error: ..." with
 * what to do about it. It returns
 *   0
 *   -EINVAL                 wrong arguments
 *   -EIO                    the hardware did not answer: the same command may be run again
 *   another negative error
 *   SHELL_CMD_HELP_PRINTED  it only explained something
 */
#ifndef COMMANDS_H
#define COMMANDS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/shell/shell.h>

#include "board.h"
#include "names.h"

/* What else a command may need besides its arguments */
struct command_input {
    const char *line; /* the command as it was written */
    const char *body; /* the lines after the command, including the end mark */
    size_t len;
    bool knows_manual; /* the LLM still sees the output of "function manual" */
};
extern struct command_input command_input;

/* All rules, active or saved: rule.c. Only with CONFIG_APP_RULE. */
void command_print_rules(const struct shell *sh);

/* function.c, only with CONFIG_APP_FUNCTION: the loaded ones */
void command_print_functions(const struct shell *sh);
/* Why functions_prepare() returned err for this call. Returns what the command returns. */
int command_print_call_error(const struct shell *sh, const char *name, size_t num_args, int err);

#endif
