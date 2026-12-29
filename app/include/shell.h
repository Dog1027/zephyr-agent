/* Commands for the LLM: Zephyr's shell behind a list of allowed commands */
#ifndef SHELL_H
#define SHELL_H

#include <stdbool.h>
#include <stddef.h>

#include "tools.h"

/* In the output of "help asm" */
#define SHELL_MANUAL_TITLE "ASSEMBLY MANUAL"

/* The allowed commands for the system prompt */
void shell_describe(struct mj_out *out);

/* Finds the next command in an answer, starting with "$", including the text up to the end
 * mark of "<<END". Returns NULL if there is none.
 */
const char *shell_find(const char *s, size_t *len);

/* Runs a command found by shell_find(), or a program starting with .func. knows_manual tells
 * whether the LLM can see the output of "help asm". Returns the output, which is valid until
 * the next call and starts with "error" if the command failed.
 */
const char *shell_run(const char *cmd, size_t len, bool knows_manual, enum tools_status *status);

#endif
