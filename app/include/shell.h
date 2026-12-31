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

/* Whether s starts with a command that the LLM may use */
bool shell_is_command(const char *s);

/* The output of function manual contains this */
#define SHELL_MANUAL_TITLE "ASSEMBLY MANUAL"

struct shell_result {
    const char *output; /* valid until the next command; starts with "error" if it failed */
    bool failed;
    bool temporary; /* the hardware failed: the same command may work the next time */
};

/* Runs one command. shell_run() is for the user and the rules at boot, with every command in the firmware.
 * shell_run_llm() only runs our own and those of Zephyr with a file in llm_commands/. knows_manual: see struct command_input.
 *
 * The only way in and out: all commands pass here. Neither judges what a command does. Whatever is to be checked, asked or
 * recorded belongs here, before or after running it, for all or only for the LLM.
 */
struct shell_result shell_run(const char *cmd, size_t len);
struct shell_result shell_run_llm(const char *cmd, size_t len, bool knows_manual);

#endif
