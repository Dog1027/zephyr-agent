/* What the LLM is to remember across conversations, for example how to use a connected device.
 * Stored in flash and part of every request. Without CONFIG_APP_MEMORY, memory_none.c takes its place, and there is nothing.
 */
#ifndef MEMORY_LIST_H
#define MEMORY_LIST_H

#include <stddef.h>
#include <stdint.h>

#define MEMORY_MAX      8
#define MEMORY_MAX_NAME 15
#define MEMORY_MAX_TEXT 200 /* bytes */

struct memory {
    uint32_t number; /* the lowest is the oldest */
    char name[MEMORY_MAX_NAME + 1]; /* empty: not used */
    char text[MEMORY_MAX_TEXT + 1];
};

/* After chat_config_load() */
void memory_list_load(void);

/* NULL if i is not used. i < MEMORY_MAX. */
const struct memory *memory_list_get(size_t i);

/* Replaces the memory with the same name, or else the oldest one if all are used. That one is
 * copied to forgotten, otherwise its name is empty. Name and text must fit. Returns the error of
 * the flash; then nothing was changed.
 */
int memory_list_add(const char *name, const char *text, struct memory *forgotten);

/* Returns -ENOENT if there is none */
int memory_list_remove(const char *name);

#endif
