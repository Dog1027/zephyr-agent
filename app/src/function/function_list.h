/* The functions of the LLM, by name. Their source is kept, and checked and assembled each time it is
 * used. For the main thread only.
 */
#ifndef FUNCTION_LIST_H
#define FUNCTION_LIST_H

#include <stdbool.h>
#include <stddef.h>

#define FUNCTION_LIST_MAX        8
#define FUNCTION_LIST_MAX_SOURCE 2048 /* bytes of one, without comments */

enum function_state {
    FUNCTION_NONE,
    FUNCTION_LOADED, /* gone after a restart */
    FUNCTION_CHANGED, /* an older version is saved */
    FUNCTION_SAVED,
};

/* Loads the saved ones. After chat_config_load(). */
void function_list_load(void);

/* Replaces the one with the same name. Returns -E2BIG if it is too long, -ENOSPC if there is no
 * room for it; then nothing was changed.
 */
int function_list_add(const char *name, const char *source, size_t len);

/* NULL if there is none. Valid until the next change. */
const char *function_list_source(const char *name, size_t *len);
enum function_state function_list_state(const char *name);

/* NULL from the number of functions on */
const char *function_list_name(size_t i);

/* Both return -ENOENT if there is none, -ENOSPC if the flash is full, or its error */
int function_list_save(const char *name);
int function_list_remove(const char *name); /* also in flash */

#endif
