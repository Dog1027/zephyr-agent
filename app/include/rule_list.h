/* The commands of the rules, as they were written. Those of rule create are kept in flash; those of rule test are not,
 * and hide the kept one with the same name until they are removed. For the main thread only.
 */
#ifndef RULE_LIST_H
#define RULE_LIST_H

#include <stdbool.h>
#include <stddef.h>

#include "runtime.h"

#define RULE_LIST_MAX         (RUNTIME_MAX_RULES + 4) /* more than can run, because of the hidden ones */
#define RULE_LIST_MAX_COMMAND 250 /* bytes */

/* Reads the saved ones, without starting them. After chat_config_load(). False if there are none. */
bool rule_list_load(void);
/* Starts them, without asking the user */
void rule_list_start(void);

/* Whether rule_list_add() has a place for it */
bool rule_list_has_room(const char *name, bool save);

/* Call when a rule was started. save: also in flash, and replaces all others with this name. once: it ends by itself,
 * and is then deleted. Returns an error of the flash, or -ENOSPC.
 */
int rule_list_add(const char *name, const char *command, bool save, bool once);

/* What was started last, NULL if there is none */
const char *rule_list_command(const char *name);
/* What will be there after a restart, NULL if nothing */
const char *rule_list_saved_command(const char *name);

/* Whether the command of a rule calls this function. May also find it in the text of a notification, that does no
 * harm.
 */
bool rule_list_has_call(const char *command, const char *function);

/* i < RULE_LIST_MAX. NULL if it is not used, or hidden. */
const char *rule_list_name(size_t i);

/* Return an error of the flash, or -ENOENT */
int rule_list_remove(const char *name); /* also in flash */
int rule_list_remove_unsaved(const char *name);

/* Deletes those that have ended by themselves. Call it often. */
void rule_list_forget_finished(void);

#endif
