/* Remembers over a reset which function was running when the system crashed */
#ifndef CRASH_H
#define CRASH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "base.h"

#define CRASH_MAX_ENTRIES 11

struct crash_info {
    enum {
        CRASH_NONE,
        CRASH_FAULT, /* CPU exception or kernel error */
        CRASH_HANG, /* watchdog reset while a function was running */
        CRASH_BROWNOUT, /* the supply voltage was too low */
    } kind;
    char name[APP_MAX_NAME + 1]; /* empty: not inside a function */
    uint32_t pc;
    uint32_t cause;
};

/* Call once at boot, before the runtime starts: returns and clears the record */
void crash_boot(struct crash_info *info);

/* For functions.c: entry is the slot, below CRASH_MAX_ENTRIES. Several can be running, if they wait for
 * the hardware.
 */
void crash_set_name(size_t entry, const char *name);
void crash_enter(size_t entry);
void crash_leave(size_t entry);

#endif
