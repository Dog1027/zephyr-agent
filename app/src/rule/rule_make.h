/* Makes and ends rules from the text of a command: what the command rule does, without its texts. For the main thread only.
 * In rules.c.
 */
#ifndef RULE_MAKE_H
#define RULE_MAKE_H

#include <stdbool.h>
#include <stddef.h>

#include "rule.h"
#include "runtime.h"

struct rule_made {
    char name[APP_MAX_NAME + 2]; /* one more, to see that it is too long */
    bool after; /* RULE_AFTER: never saved */
    bool once;
    int save_error; /* it runs, but is gone after a restart */
    /* If there is no rule: one of these, or neither if there is no room */
    char error[256];
    const struct rule_call *call; /* functions_prepare() returned an error for it */
};

/* text: NAME when ... do ... Starts it, instead of the one with the same name. save: also after a restart, otherwise it is
 * a test. Returns -EBUSY if there is no room, or another error; then nothing was changed.
 */
int rule_make(const char *text, bool save, struct rule_made *made);

/* Another active rule that switches one of its pins. False if there is none. */
bool rule_shares_pin(const char *name, struct runtime_info *other);

/* The name in a text that is nothing else, written like that of a new rule: "light on" is light_on */
void rule_read_name(const char *text, char *name, size_t cap);

/* Ends it and deletes it, also the saved one. But if that is hidden by a test, this only ends the test: then *before is the
 * text of the saved one for rule_make(), otherwise NULL. Returns -ENOENT if there is none, -EIO if the flash cannot be written.
 */
int rule_remove(const char *name, const char **before);

#endif
