/* Shell commands that run at every boot, one per line. Stored in flash. For the main thread only. */
#ifndef BOOT_LIST_H
#define BOOT_LIST_H

#include <stdbool.h>
#include <stddef.h>

/* Reads the list. After chat_config_load(). */
void boot_list_load(void);

/* Runs it, without asking the user */
void boot_list_run(void);

/* All lines, empty if there are none */
const char *boot_list(void);

/* Return -ENOSPC if there is no room, -ENOENT if there is no such line (from 1 on), or the error
 * of the flash; then nothing was changed.
 */
int boot_list_add(const char *command);
int boot_list_remove(size_t line);

#endif
