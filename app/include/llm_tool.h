/* The only tool of the LLM, called like the tools of other agents ("tool_calls" of the
 * OpenAI API): shell, with one argument, command. New abilities are new commands, see
 * commands/commands.h, not new tools.
 */
#ifndef LLM_TOOL_H
#define LLM_TOOL_H

#include <stddef.h>

#include "minijson.h"

/* The value of "tools" in a request */
void llm_tool_describe(struct mj_out *out);

/* The command in one element of "tool_calls". Returns its length, or -1 if there is none or it
 * does not fit.
 */
int llm_tool_command(struct mj call, char *out, size_t cap);

#endif
