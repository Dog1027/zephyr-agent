/* What programs on the board report by themselves, while nobody asks. The user sees it at
 * once, the LLM with the next message of the user.
 */
#ifndef EVENTS_H
#define EVENTS_H

#include <stdbool.h>
#include <stdint.h>

#include "minijson.h"

enum event_kind {
    EVENT_NOTIFY, /* value: what the program reports */
    EVENT_TEXT, /* events_add_text() */
    EVENT_STOPPED, /* after too many failures; value: the last code */
};

/* For any thread, does not wait. The same event again only increases a counter. */
void events_add(enum event_kind kind, const char *program, int32_t value);
void events_add_text(const char *program, const char *text);

/* The program was removed or replaced: what was not shown yet is not shown any more, and
 * a new one with this name is shown at once
 */
void events_forget(const char *program);

/* Whether there is something new for the user. The same event at most every 10 s. */
bool events_pending(void);
/* Prints it, one line each */
void events_print(void);

/* Everything since the last call, for the LLM */
void events_describe(struct mj_out *out);

#endif
