/* The commands of the LLM and the user, run with Zephyr's shell */
#ifndef SHELL_H
#define SHELL_H

#include <stdbool.h>
#include <stddef.h>

#include "minijson.h"

/* The help of the commands, for the description of the tool */
void shell_describe(struct mj_out *out);

/* The first command in s, including the text up to the end mark of "<<EOF". The next one starts
 * after it. Returns NULL if there is none.
 */
const char *shell_find(const char *s, size_t *len);

/* Whether s starts with a command */
bool shell_is_command(const char *s);

/* The output of function manual contains this */
#define SHELL_MANUAL_TITLE "ASSEMBLY MANUAL"

struct shell_result {
    const char *output; /* valid until the next command; starts with "error" if it failed */
    bool failed;
    bool temporary; /* the hardware failed: the same command may work the next time */
    bool changed; /* the board */
    bool refused; /* by the user */
};

/* Runs one command. knows_manual: see struct command_input.
 *
 * The only way in and out: the commands of the LLM, of the user and of the rules at boot all pass here. It does not judge
 * what they do. Whatever is to be checked, asked or recorded for all commands belongs here, before or after running them.
 */
struct shell_result shell_run(const char *cmd, size_t len, bool knows_manual);

#endif
