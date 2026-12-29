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

/* What else a command may need besides its arguments */
struct command_input {
    const char *body; /* the lines after the command, including the end mark */
    size_t len;
    bool knows_manual; /* the LLM still sees the output of "man asm" */
    char name[16]; /* first word of the command */
};
extern struct command_input command_input;

/* All allowed commands: shell.c */
void command_print_list(const struct shell *sh);

/* The assembly manual, starting with this title: help.c */
#define COMMAND_MANUAL_TITLE "ASSEMBLY MANUAL"
void command_print_manual(const struct shell *sh);

/* By name, "GPIO8" or "8". Prints an error and returns NULL if there is none: pin.c */
const struct fasm_pin *command_find_pin(const struct shell *sh, const char *name);

/* Asks the user if one of the pins in mask requires it. False if refused: pin.c */
bool command_confirm_pins(const struct shell *sh, uint32_t mask);

/* Prepares a program that controls one pin. Only one function can use a pin, so its name is
 * enough to identify the program, and a new one replaces the old one: rule.c
 */
struct isa_rule command_rule(const struct fasm_pin *pin);

/* Checks and starts a program and prints the result, followed by note: func.c. Returns like a
 * command.
 */
int command_load(const struct shell *sh, const char *source, size_t len, bool ask, const char *note);

#endif
