/* The commands of the running rules, as they were written, and which of them are kept over a restart.
 * For the main thread only.
 */
#ifndef RULE_LIST_H
#define RULE_LIST_H

#include <stdbool.h>
#include <stddef.h>

#define RULE_LIST_MAX_COMMAND 240 /* bytes */

enum rule_state {
    RULE_NOT_SAVED,
    RULE_CHANGED, /* an older version is saved */
    RULE_SAVED,
};

/* Reads the saved ones, without starting them. After chat_config_load(). False if there are none. */
bool rule_list_load(void);
/* Starts them, without asking the user */
void rule_list_start(void);

/* Call when a rule was started. False if the command is too long to be kept. */
bool rule_list_add(const char *name, const char *command);

/* NULL if there is none */
const char *rule_list_command(const char *name);
enum rule_state rule_list_state(const char *name);

/* i < RUNTIME_MAX_RULES. NULL if it is not used. */
const char *rule_list_name(size_t i);

/* Return an error of the flash, or -ENOENT */
int rule_list_save(const char *name);
int rule_list_remove(const char *name); /* also in flash */

#endif
