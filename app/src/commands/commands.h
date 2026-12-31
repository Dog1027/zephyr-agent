/* The commands that only this firmware has, one file each.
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
#include "rule.h"
#include "runtime.h"

/* What else a command may need besides its arguments */
struct command_input {
    const char *line; /* the command as it was written */
    const char *body; /* the lines after the command, including the end mark */
    size_t len;
    bool knows_manual; /* the LLM still sees the output of "function manual" */
};
extern struct command_input command_input;

/* All rules, active or saved: rule.c */
void command_print_rules(const struct shell *sh);

/* The loaded ones: function.c */
void command_print_functions(const struct shell *sh);

/* Puts a function that a rule calls into a slot of functions.h. Prints an error and returns it like a command otherwise:
 * function.c
 */
int command_prepare_call(const struct shell *sh, const struct rule_call *call, uint8_t *slot);

/* Too many rules or functions: prints an error and returns it: rule.c */
int command_print_full(const struct shell *sh);

#endif
