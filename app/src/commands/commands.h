/* The commands that only this firmware has, one file each.
 *
 * To add one:
 *   1. write a file here that registers it with SHELL_CMD_ARG_REGISTER, as for any Zephyr
 *      shell, and add the file to CMakeLists.txt
 *   2. add a line to the list in shell.c; this is enough for a command of Zephyr itself
 *
 * A command prints its result for the LLM with shell_print(), errors as "error: ..." with
 * what to do about it. It returns
 *   0
 *   -EINVAL                 wrong arguments: the usage is added to the output
 *   -EIO                    the hardware did not answer: the same command may be run again
 *   another negative error
 *   -ECANCELED              refused by the user
 *   SHELL_CMD_HELP_PRINTED  it only explained something
 */
#ifndef COMMANDS_H
#define COMMANDS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/shell/shell.h>

#include "isa.h"
#include "names.h"
#include "runtime.h"

/* What else a command may need besides its arguments */
struct command_input {
    const char *line; /* the command as it was written */
    const char *body; /* the lines after the command, including the end mark */
    size_t len;
    bool knows_manual; /* the LLM still sees the output of "man asm" */
    char name[16]; /* first word of the command */
};
extern struct command_input command_input;

/* Of its subcommands: shell.c */
void command_print_usage(const struct shell *sh, const char *cmd);

/* All rules, active or saved: rule.c */
void command_print_rules(const struct shell *sh);

/* The loaded ones: function.c */
void command_print_functions(const struct shell *sh);

/* All allowed commands: shell.c */
void command_print_list(const struct shell *sh);

/* The assembly manual, starting with this title: help.c */
#define COMMAND_MANUAL_TITLE "ASSEMBLY MANUAL"
void command_print_manual(const struct shell *sh);

/* By name, "GPIO8" or "8". Prints an error and returns NULL if there is no such output: pin.c */
const struct fasm_pin *command_find_output(const struct shell *sh, const char *name);

/* Asks the user if one of the pins in mask requires it. False if refused: pin.c */
bool command_confirm_pins(const struct shell *sh, uint32_t mask);

/* Whether a new rule or function can have this name. Prints an error and returns it otherwise: rule.c */
int command_check_name(const struct shell *sh, const char *name);

/* The rule behind pin PIN blink: rule.c */
int command_blink(const struct shell *sh, const struct fasm_pin *pin, uint32_t ms);
void command_end_blink(const struct fasm_pin *pin);

/* Working memory of the assembler for all commands: function.c */
extern struct fasm command_fasm;

/* Prints an error and returns a negative number: function.c */
int command_print_error(const struct shell *sh, enum runtime_err err, const char *source, size_t len);

/* Functions of builtins.h that the shell may use. These print an error and return it like a command:
 * function.c
 */
#define COMMAND_MAX_ARGS 7
int command_find_builtin(const struct shell *sh, const char *name, size_t num_args, const struct fasm_builtin **builtin);
int command_parse_numbers(const struct shell *sh, size_t argc, char **argv, int32_t *out);
int command_call_builtin(const struct shell *sh, const struct fasm_builtin *builtin, const int32_t *args, int32_t *result);

#endif
