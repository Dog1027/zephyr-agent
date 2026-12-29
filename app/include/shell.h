/* The commands of the LLM: finds them in an answer and runs them with Zephyr's shell */
#ifndef SHELL_H
#define SHELL_H

#include <stdbool.h>
#include <stddef.h>

#include "minijson.h"

/* The allowed commands, for the system prompt */
void shell_describe(struct mj_out *out);

/* Finds the next command in an answer, starting with "$", including the text up to the end
 * mark of "<<END". Returns NULL if there is none.
 */
const char *shell_find(const char *s, size_t *len);

/* A complete program in an answer without commands: LLMs like to show it and ask whether to
 * load it. shell_run() loads it like "func load". Returns NULL if there is none.
 */
const char *shell_find_program(const char *s, size_t *len);

struct shell_result {
    const char *output; /* valid until the next command; starts with "error" if it failed */
    bool failed;
    bool changed; /* the board */
    bool refused; /* by the user */
};

/* Runs what one of the functions above found. knows_manual: see struct command_input. */
struct shell_result shell_run(const char *cmd, size_t len, bool knows_manual);

#endif
