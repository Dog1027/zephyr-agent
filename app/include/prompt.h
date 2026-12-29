/* What the LLM is told before the conversation */
#ifndef PROMPT_H
#define PROMPT_H

#include "minijson.h"

/* Writes the system prompt as the content of a JSON string */
void prompt_write(struct mj_out *out);

#endif
