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

/* All allowed commands: shell.c */
void command_print_list(const struct shell *sh);

/* The assembly manual, starting with this title: help.c */
#define COMMAND_MANUAL_TITLE "ASSEMBLY MANUAL"
void command_print_manual(const struct shell *sh);

/* By name, "GPIO8" or "8". Prints an error and returns NULL if there is no such output: pin.c */
const struct fasm_pin *command_find_output(const struct shell *sh, const char *name);

/* Asks the user if one of the pins in mask requires it. False if refused: pin.c */
bool command_confirm_pins(const struct shell *sh, uint32_t mask);

/* Prepares a program that controls one pin. Only one can use a pin, so its name is enough to
 * identify it, and a new one replaces the old one: rule.c
 */
struct isa_rule command_rule(const struct fasm_pin *pin);

/* Working memory of the assembler for all commands: program.c */
extern struct fasm command_fasm;

/* Print an error and return a negative number: program.c */
int command_print_error(const struct shell *sh, enum runtime_err err, const char *source, size_t len);
int command_no_program(const struct shell *sh, const char *name);

/* argv: name and numbers of a function in calls.h. Calls it, or only checks that if result is
 * NULL. args has room for COMMAND_MAX_ARGS. Returns like a command: program.c
 */
#define COMMAND_MAX_ARGS 7
int command_call(const struct shell *sh, size_t argc, char **argv, const struct fasm_call **call, int32_t *args,
    int32_t *result);

/* Runs a program every period_ms and prints the result, followed by note. Returns like a
 * command: job.c
 */
int command_start(const struct shell *sh, const char *source, size_t len, uint32_t period_ms, const char *note);
/* Prints an error if s is no time: job.c */
bool command_parse_ms(const struct shell *sh, const char *s, uint32_t *ms);

/* The command that started a job, NULL if there is none: job.c */
#define COMMAND_MAX_BOOT 200 /* bytes */
const char *command_of_job(const char *name);

/* Numbered lines: boot.c */
void command_print_boot_list(const struct shell *sh);

#endif
