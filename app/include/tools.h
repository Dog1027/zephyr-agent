/* What the LLM can do on the board */
#ifndef TOOLS_H
#define TOOLS_H

#include <stddef.h>

#include "minijson.h"

/* Definitions for the system prompt: names, descriptions and JSON schemas */
extern const char tools_json[];

/* Runs a tool and writes the result for the LLM as text. Asks the user first
 * where that is required.
 */
void tools_call(const char *name, struct mj args, char *result, size_t cap);

/* Inputs, pins and functions, as shown by /status and get_status */
void tools_status(char *out, size_t cap);

/* Inputs and pins for the system prompt */
void tools_describe_hardware(struct mj_out *out);

#endif
