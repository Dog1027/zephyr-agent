/* Functions that start again after a restart. Their source is stored, so that it is checked and
 * assembled again every time. For the main thread only.
 */
#ifndef SAVED_H
#define SAVED_H

#include <stdbool.h>
#include <stddef.h>

#include "runtime.h"

#define SAVED_MAX_SOURCE 2048 /* without comments */

enum saved_state {
    SAVED_NO,
    SAVED_YES,
    SAVED_OLDER, /* another version of it */
};

/* Loads what is stored in flash and prints the result. Not if skip: then something of it may
 * have caused the last restart. After chat_config_load().
 */
void saved_restore(bool skip);

/* Call after a function was loaded: keeps its source in RAM, in case it is to be saved.
 * custom: not written by the firmware.
 */
void saved_keep(const char *name, const char *source, size_t len, bool custom);
bool saved_is_custom(const char *name);
/* False if the source is too long */
bool saved_fits(const char *name);

/* If saved_fits(). Returns -ENOSPC if there are too many, or the error of the flash. */
int saved_save(const char *name);

/* Forgets the source, also in flash. Returns -ENOENT if it was not saved, or the error of the
 * flash.
 */
int saved_remove(const char *name);

enum saved_state saved_state(const char *name);

/* Names in flash, NULL if i is not used. i < RUNTIME_MAX_FUNCS. */
const char *saved_name(size_t i);

#endif
