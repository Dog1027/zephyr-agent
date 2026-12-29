/* What the LLM can do on the board */
#ifndef TOOLS_H
#define TOOLS_H

#include <stddef.h>

#include "minijson.h"

/* Definitions for the system prompt: names, descriptions and JSON schemas */
extern const char tools_json[];

enum tools_status {
    TOOLS_NO_CHANGE = 0, /* read something, or an error */
    TOOLS_DONE, /* changed the board */
    TOOLS_REFUSED, /* by the user */
};

/* Runs a tool and writes the result for the LLM as text; errors start with "error". Asks the user first
 * where that is required.
 */
enum tools_status tools_call(const char *name, struct mj args, char *result, size_t cap);

/* Inputs, pins and functions, as shown by /status and get_status */
void tools_status(char *out, size_t cap);

/* Inputs and pins for the system prompt */
void tools_describe_hardware(struct mj_out *out);

/* Like load_function with a program given as plain text, without a description */
enum tools_status tools_load_program(const char *program, size_t len, char *result, size_t cap);

#endif
