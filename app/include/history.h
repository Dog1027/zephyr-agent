/* The messages sent to the LLM after the system prompt */
#ifndef HISTORY_H
#define HISTORY_H

#include <stdbool.h>
#include <stddef.h>

#include "minijson.h"

/* A turn starts with a message of the user. The oldest turns are dropped when the memory is
 * full.
 */
void history_begin_turn(void);
void history_cancel_turn(void);
void history_reset(void);

/* Adds a message, written with mj_text() in between. history_end() returns 0, or -ENOMEM if
 * it does not fit even alone; then nothing is left of it.
 */
struct mj_out *history_begin(const char *role);
int history_end(void);
int history_add(const char *role, const char *content);

/* An answer with tool calls, given as JSON. Every call must be followed by its result:
 * history_begin_result(), mj_text(), history_end().
 */
int history_add_calls(const char *content, struct mj calls);
struct mj_out *history_begin_result(struct mj call_id);

/* A last short message for which there is always room */
void history_add_note(const char *role, const char *content);

/* text must not contain characters that JSON escapes */
bool history_contains(const char *text);

/* The messages as JSON, each with a leading comma */
const char *history_json(size_t *len);

#endif
