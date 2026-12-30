/* The commands that only this firmware has, one file each.
 *
 * To add one:
 *   1. write a file here that registers it with SHELL_CMD_ARG_REGISTER, as for any Zephyr
 *      shell, and add the file to CMakeLists.txt
 *   2. add a line to the list in shell.c; this is enough for a command of Zephyr itself
 * The help text is what COMMAND -h prints and what the LLM is told: the complete command line, then
 * what it does. No % in it.
 *
 * A command prints its result for the LLM with shell_print(), errors as "error: ..." with
 * what to do about it. It returns
 *   0
 *   -EINVAL                 wrong arguments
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

#include "board.h"
#include "isa.h"
#include "names.h"
#include "runtime.h"

/* What else a command may need besides its arguments */
struct command_input {
    const char *line; /* the command as it was written */
    const char *body; /* the lines after the command, including the end mark */
    size_t len;
    bool knows_manual; /* the LLM still sees the output of "function manual" */
};
extern struct command_input command_input;

/* Commands of Zephyr cannot be changed, but the list in shell.c can name a function to call before
 * and one to call after them:
 *   before  only lets the command run, or refuses it. It returns 0 or, with a message in text, a
 *           negative error as above. It never changes the command.
 *   after   only adds something: text is appended to the output of a command that succeeded.
 * A command that needs a lot of this, or that is dangerous, is not made for the LLM: rather write
 * one here instead of all of it.
 */
struct command_hook {
    size_t argc;
    char *argv[CONFIG_SHELL_ARGC_MAX]; /* as the handler of the command gets them, but from the first word on */
    char text[256];
};

/* For i2c of Zephyr: i2c.c */
extern const char command_note_i2c[];
int command_before_i2c(struct command_hook *hook);
void command_after_i2c_scan(struct command_hook *hook, const char *output);
void command_after_i2c_read(struct command_hook *hook, const char *output);

/* All rules, active or saved, details: with the inputs that they read: rule.c */
void command_print_rules(const struct shell *sh, bool details);

/* The loaded ones: function.c */
void command_print_functions(const struct shell *sh);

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

/* A function of builtins.h that the shell may use. Prints an error and returns it like a command:
 * function.c
 */
int command_find_builtin(const struct shell *sh, const char *name, size_t num_args, const struct fasm_builtin **builtin);

#endif
