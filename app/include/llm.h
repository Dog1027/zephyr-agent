/* Connection to an OpenAI compatible API */
#ifndef LLM_H
#define LLM_H

#include <stddef.h>

#include "minijson.h"

/* Writes the request body; called twice, first to get the length */
typedef void (*llm_body_t)(struct mj_out *out);

/* Requests <server><path>, e.g. "/chat/completions". body NULL means GET. Prints
 * the reason and returns a negative error on failure, otherwise the length of
 * the NUL-terminated response body.
 */
int llm_request(const char *path, llm_body_t body, char *response, size_t cap);

#endif
