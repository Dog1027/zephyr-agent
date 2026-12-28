/* Connection to an OpenAI compatible API */
#ifndef LLM_H
#define LLM_H

#include <errno.h>
#include <stddef.h>

#include "minijson.h"

/* Writes the request body; called twice, first to get the length */
typedef void (*llm_body_t)(struct mj_out *out);

#define LLM_E_TEMPORARY (-EAGAIN) /* worth trying again */
#define LLM_E_CANCELLED (-ECANCELED) /* the user pressed Ctrl-C */

/* Requests <server><path>, e.g. "/chat/completions". body NULL means GET. Prints
 * the reason and returns one of the above or another negative error on failure, otherwise the length of
 * the NUL-terminated response body.
 */
int llm_request(const char *path, llm_body_t body, char *response, size_t cap);

#endif
