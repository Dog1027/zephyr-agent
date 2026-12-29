/* /debug: prints what is sent to and received from the LLM */
#ifndef LLM_DEBUG_H
#define LLM_DEBUG_H

#include <stddef.h>
#include <stdint.h>

#include "llm.h"

enum llm_debug_mode {
    LLM_DEBUG_OFF = 0,
    LLM_DEBUG_ON, /* new messages, reasoning, answers, tokens and time */
    LLM_DEBUG_RAW, /* the complete JSON in both directions */
};

/* Off after a reboot */
void llm_debug_set(enum llm_debug_mode mode);

/* Both print nothing if it is off. buf is working memory for one decoded message. */
void llm_debug_request(llm_body_t body, char *buf, size_t cap);
void llm_debug_response(const char *response, size_t len, int64_t ms, char *buf, size_t cap);

#endif
