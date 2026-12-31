/* What the rest of the firmware knows about rules. The language is in rule.h, those that run are in runtime.h, and those
 * that are kept in rule_list.h: only the rules themselves use these. The command status has command_print_rules().
 */
#ifndef RULES_H
#define RULES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Reads the saved ones, without starting them. After chat_config_load(). False if there are none. */
bool rules_load(void);
/* Runs their commands again */
void rules_start_saved(void);
/* Deletes those that have ended by themselves. Call it often. */
void rules_forget_finished(void);

/* Active or saved */
bool rules_exists(const char *name);

/* --- For the command function --- */

/* The active rules that use a loaded function: starts with *i = 0, returns the name of the next one and how many numbers
 * it gives the function, or NULL. A rule may use it twice.
 */
const char *rules_next_using(const char *function, size_t *i, size_t *num_args);
/* The same for the saved ones, each only once */
const char *rules_next_saved_using(const char *function, size_t *i);
/* Calls replace() for each slot of functions.h with this function, while its rule does not run. The rules otherwise go on
 * as before. One that was stopped after failures starts again.
 */
void rules_update_function(const char *function, void (*replace)(uint8_t slot));

#endif
