/* The programs of the LLM, by name. Their source is kept, and checked and assembled each time it is
 * used. For the main thread only.
 */
#ifndef PROGRAMS_H
#define PROGRAMS_H

#include <stdbool.h>
#include <stddef.h>

#define PROGRAMS_MAX        8
#define PROGRAMS_MAX_SOURCE 2048 /* bytes of one, without comments */

enum program_state {
    PROGRAM_NONE,
    PROGRAM_LOADED, /* gone after a restart */
    PROGRAM_CHANGED, /* an older version is saved */
    PROGRAM_SAVED,
};

/* Loads the saved ones. After chat_config_load(). */
void programs_restore(void);

/* Replaces the one with the same name. Returns -E2BIG if it is too long, -ENOSPC if there is no
 * room for it; then nothing was changed.
 */
int programs_add(const char *name, const char *source, size_t len);

/* NULL if there is none. Valid until the next change. */
const char *programs_source(const char *name, size_t *len);
enum program_state programs_state(const char *name);

/* NULL from the number of programs on */
const char *programs_name(size_t i);

/* Both return -ENOENT if there is none, -ENOSPC if the flash is full, or its error */
int programs_save(const char *name);
int programs_remove(const char *name); /* also in flash */

#endif
