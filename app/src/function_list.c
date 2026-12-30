#include "function_list.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/util.h>

#include "fasm.h"

#define NO_SLOT -1

/* The sources, one after the other in the order of functions[] */
static char pool[6144];
static size_t pool_used;
static struct function {
    char name[FASM_MAX_NAME + 1];
    size_t len;
    int slot; /* in flash, or NO_SLOT */
    bool changed; /* since it was saved */
} functions[FUNCTION_LIST_MAX];
static size_t num_functions;

/* As it is stored in flash */
static struct {
    char name[FASM_MAX_NAME + 1];
    char source[FUNCTION_LIST_MAX_SOURCE];
} record;

/* start: where its source begins in the pool */
static struct function *find(const char *name, size_t *start)
{
    *start = 0;
    for (size_t i = 0; i < num_functions; i++) {
        if (strcmp(functions[i].name, name) == 0) {
            return &functions[i];
        }
        *start += functions[i].len;
    }
    return NULL;
}

/* Without comments, indentation and empty lines. Returns the length, 0 if it does not fit. */
static size_t copy_source(char *dst, size_t cap, const char *source, size_t len)
{
    const char *end = source + len;
    size_t n = 0;

    while (source < end) {
        const char *eol = memchr(source, '\n', (size_t)(end - source));
        const char *next = eol != NULL ? eol + 1 : end;
        const char *stop = memchr(source, '#', (size_t)(next - source));
        size_t line;

        stop = stop != NULL ? stop : next;
        while (source < stop && strchr(" \t\r\n", *source) != NULL) {
            source++;
        }
        while (stop > source && strchr(" \t\r\n", stop[-1]) != NULL) {
            stop--;
        }
        line = (size_t)(stop - source);
        if (line > 0) {
            if (line + 1 > cap - n) {
                return 0;
            }
            memcpy(dst + n, source, line);
            n += line;
            dst[n++] = '\n';
        }
        source = next;
    }
    return n;
}

static void drop(struct function *p, size_t start)
{
    pool_used -= p->len;
    memmove(pool + start, pool + start + p->len, pool_used - start);
    num_functions--;
    memmove(p, p + 1, (size_t)(&functions[num_functions] - p) * sizeof(*p));
}

int function_list_add(const char *name, const char *source, size_t len)
{
    struct function new = { .slot = NO_SLOT };
    size_t start;
    struct function *old = find(name, &start);

    new.len = copy_source(record.source, sizeof(record.source), source, len);
    if (new.len == 0) {
        return -E2BIG;
    }
    if ((old == NULL && num_functions == FUNCTION_LIST_MAX)
        || pool_used - (old != NULL ? old->len : 0) + new.len > sizeof(pool)) {
        return -ENOSPC;
    }
    snprintf(new.name, sizeof(new.name), "%s", name);
    if (old != NULL) {
        new.slot = old->slot;
        new.changed = old->changed || old->len != new.len
            || memcmp(pool + start, record.source, new.len) != 0;
        drop(old, start);
    }
    memcpy(pool + pool_used, record.source, new.len);
    pool_used += new.len;
    functions[num_functions++] = new;
    return 0;
}

const char *function_list_source(const char *name, size_t *len)
{
    size_t start;
    const struct function *p = find(name, &start);

    if (p == NULL) {
        return NULL;
    }
    *len = p->len;
    return pool + start;
}

enum function_state function_list_state(const char *name)
{
    size_t start;
    const struct function *p = find(name, &start);

    if (p == NULL) {
        return FUNCTION_NONE;
    }
    return p->slot == NO_SLOT ? FUNCTION_LOADED : p->changed ? FUNCTION_CHANGED : FUNCTION_SAVED;
}

const char *function_list_name(size_t i)
{
    return i < num_functions ? functions[i].name : NULL;
}

/* --- In flash --- */

/* program/0 and so on: the name from older versions, so that what they saved is still found */
#define KEY "program/%d"

/* len 0 deletes it */
static int store(int slot, size_t len)
{
    char key[16];

    if (!IS_ENABLED(CONFIG_SETTINGS)) { /* QEMU */
        return 0;
    }
    snprintf(key, sizeof(key), KEY, slot);
    return len > 0 ? settings_save_one(key, &record, len) : settings_delete(key);
}

/* There are as many slots as functions, so one is free */
static int free_slot(void)
{
    uint32_t used = 0;
    int slot = 0;

    for (size_t i = 0; i < num_functions; i++) {
        used |= functions[i].slot != NO_SLOT ? BIT(functions[i].slot) : 0;
    }
    while ((used & BIT(slot)) != 0) {
        slot++;
    }
    return slot;
}

int function_list_save(const char *name)
{
    size_t start;
    struct function *p = find(name, &start);
    int slot, ret;

    if (p == NULL) {
        return -ENOENT;
    }
    slot = p->slot != NO_SLOT ? p->slot : free_slot();
    memcpy(record.name, p->name, sizeof(record.name));
    memcpy(record.source, pool + start, p->len);
    ret = store(slot, offsetof(__typeof__(record), source) + p->len);
    if (ret == 0) {
        p->slot = slot;
        p->changed = false;
    }
    return ret;
}

int function_list_remove(const char *name)
{
    size_t start;
    struct function *p = find(name, &start);
    int ret;

    if (p == NULL) {
        return -ENOENT;
    }
    ret = p->slot != NO_SLOT ? store(p->slot, 0) : 0;
    if (ret == 0) {
        drop(p, start);
    }
    return ret;
}

void function_list_load(void)
{
    for (int slot = 0; IS_ENABLED(CONFIG_SETTINGS) && slot < FUNCTION_LIST_MAX; slot++) {
        struct function p = { .slot = slot };
        ssize_t len;
        char key[16];

        snprintf(key, sizeof(key), KEY, slot);
        len = settings_load_one(key, &record, sizeof(record)) - (ssize_t)offsetof(__typeof__(record), source);
        if (len <= 0 || pool_used + (size_t)len > sizeof(pool)) {
            continue;
        }
        p.len = (size_t)len;
        memcpy(p.name, record.name, sizeof(p.name) - 1);
        memcpy(pool + pool_used, record.source, p.len);
        pool_used += p.len;
        functions[num_functions++] = p;
    }
}
