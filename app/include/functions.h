/* What rules need of functions, and all that they know about them. That functions are assembly is only known behind this:
 * functions.c, which also has the rest for the command function (function_exec.h). Without CONFIG_APP_FUNCTION,
 * functions_none.c takes its place, and there are no functions.
 *
 * A function that a rule uses is in a slot of its own, with its own state. Slots are only filled and replaced by the main
 * thread, and a slot is only replaced or freed while its rule does not run.
 */
#ifndef FUNCTIONS_H
#define FUNCTIONS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "base.h"

#define FUNCTIONS_MAX     8 /* in all rules together */
#define FUNCTIONS_SPARE   2 /* so that a rule can be replaced by a new version */
#define FUNCTIONS_SLOTS   (FUNCTIONS_MAX + FUNCTIONS_SPARE + 1) /* the last one is for running a function once */
#define FUNCTIONS_TIMEOUT 256 /* instead of the N of fail: it ran longer than about 100 ms */

/* --- The loaded ones --- */

/* Those that are saved, at boot. After chat_config_load(). */
void functions_load(void);
/* NULL from the number of functions on */
const char *functions_name(size_t i);
bool functions_exists(const char *name);
/* Keeps it over a restart. Writes nothing if it is already saved. Returns an error of the flash. */
int functions_save(const char *name);

/* --- Slots --- */

/* Puts a function, a loaded one or one of the firmware, into a free slot. Returns -EBUSY if there is none. All other errors
 * are explained by command_print_call_error().
 */
int functions_prepare(const char *name, size_t num_args, uint8_t *slot);

/* 0, the N of fail, or FUNCTIONS_TIMEOUT. result is what it returned. caller: a name for its notifications, which must stay
 * valid while it runs.
 */
int32_t functions_run(uint8_t slot, const char *caller, const int32_t args[APP_MAX_ARGS], int32_t *result);
/* The pins that it switches, bits are GPIO numbers */
uint32_t functions_gpio_used(uint8_t slot);
void functions_free(uint8_t slot);
size_t functions_in_use(void);

#endif
