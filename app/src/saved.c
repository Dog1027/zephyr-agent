#include "saved.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/util.h>

/* Sources of the loaded functions, one after the other in the order of kept[] */
static char pool[6144];
static size_t pool_used;
static struct kept {
    char name[FASM_MAX_NAME + 1];
    size_t len;
    bool custom;
    bool saved; /* exactly this version is in flash */
} kept[RUNTIME_MAX_FUNCS];
static size_t num_kept;

/* In flash. An empty name is not used. */
static char names[RUNTIME_MAX_FUNCS][FASM_MAX_NAME + 1];
static struct {
    char name[FASM_MAX_NAME + 1];
    char source[SAVED_MAX_SOURCE];
} record;

/* --- In RAM --- */

/* start: where its source begins in the pool */
static struct kept *find_kept(const char *name, size_t *start)
{
    *start = 0;
    for (size_t i = 0; i < num_kept; i++) {
        if (strcmp(kept[i].name, name) == 0) {
            return &kept[i];
        }
        *start += kept[i].len;
    }
    return NULL;
}

static void drop(const char *name)
{
    size_t start;
    struct kept *k = find_kept(name, &start);

    if (k == NULL) {
        return;
    }
    pool_used -= k->len;
    memmove(pool + start, pool + start + k->len, pool_used - start);
    num_kept--;
    memmove(k, k + 1, (size_t)(&kept[num_kept] - k) * sizeof(*k));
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

void saved_keep(const char *name, const char *source, size_t len, bool custom)
{
    struct kept *k;

    drop(name);
    if (num_kept == ARRAY_SIZE(kept)) {
        return;
    }
    len = copy_source(pool + pool_used, sizeof(pool) - pool_used, source, len);
    if (len == 0) {
        return; /* it runs, but cannot be saved */
    }
    k = &kept[num_kept++];
    *k = (struct kept){ .len = len, .custom = custom };
    snprintf(k->name, sizeof(k->name), "%s", name);
    pool_used += len;
}

bool saved_is_custom(const char *name)
{
    size_t start;
    const struct kept *k = find_kept(name, &start);

    return k != NULL && k->custom;
}

bool saved_fits(const char *name)
{
    size_t start;
    const struct kept *k = find_kept(name, &start);

    return k != NULL && k->len <= SAVED_MAX_SOURCE;
}

/* --- In flash --- */

/* RUNTIME_MAX_FUNCS if there is none. An empty name finds an unused place. */
static size_t find_name(const char *name)
{
    size_t i = 0;

    while (i < ARRAY_SIZE(names) && strcmp(names[i], name) != 0) {
        i++;
    }
    return i;
}

/* len 0 deletes it */
static int store(size_t i, size_t len)
{
    char key[12];

    if (!IS_ENABLED(CONFIG_SETTINGS)) { /* QEMU */
        return 0;
    }
    snprintf(key, sizeof(key), "func/%u", (unsigned int)i);
    return len > 0 ? settings_save_one(key, &record, len) : settings_delete(key);
}

int saved_save(const char *name)
{
    size_t start, i = find_name(name);
    struct kept *k = find_kept(name, &start);
    int ret;

    if (k == NULL || !saved_fits(name)) {
        return -EINVAL;
    }
    if (i == ARRAY_SIZE(names)) {
        i = find_name("");
    }
    if (i == ARRAY_SIZE(names)) {
        return -ENOSPC;
    }
    memcpy(record.name, k->name, sizeof(record.name));
    memcpy(record.source, pool + start, k->len);
    ret = store(i, offsetof(__typeof__(record), source) + k->len);
    if (ret == 0) {
        memcpy(names[i], k->name, sizeof(names[i]));
        k->saved = true;
    }
    return ret;
}

int saved_remove(const char *name)
{
    size_t i = find_name(name);
    int ret;

    drop(name);
    if (i == ARRAY_SIZE(names) || name[0] == '\0') {
        return -ENOENT;
    }
    ret = store(i, 0);
    if (ret == 0) {
        names[i][0] = '\0';
    }
    return ret;
}

enum saved_state saved_state(const char *name)
{
    size_t start;
    const struct kept *k = find_kept(name, &start);

    if (find_name(name) == ARRAY_SIZE(names)) {
        return SAVED_NO;
    }
    return k != NULL && k->saved ? SAVED_YES : SAVED_OLDER;
}

const char *saved_name(size_t i)
{
    return names[i][0] != '\0' ? names[i] : NULL;
}

static bool read_record(size_t i, size_t *len)
{
    ssize_t n;
    char key[12];

    snprintf(key, sizeof(key), "func/%u", (unsigned int)i);
    n = settings_load_one(key, &record, sizeof(record)) - (ssize_t)offsetof(__typeof__(record), source);
    record.name[FASM_MAX_NAME] = '\0';
    *len = n > 0 ? (size_t)n : 0;
    return n > 0;
}

static bool restore(size_t i, bool print_error)
{
    struct fasm as;
    enum runtime_err err;
    struct kept *k;
    size_t start, len;

    if (!read_record(i, &len)) {
        return false;
    }
    err = runtime_load(record.source, len, &as);
    if (err != RUNTIME_OK) {
        if (print_error) {
            printk("The saved function %s was not loaded: %s\n", record.name,
                err == RUNTIME_E_FULL ? "too many functions" : as.err_msg);
        }
        return false;
    }
    saved_keep(record.name, record.source, len, false);
    k = find_kept(record.name, &start);
    if (k != NULL) {
        k->saved = true;
    }
    printk("Started the saved function %s\n", record.name);
    return true;
}

void saved_restore(bool skip)
{
    uint32_t left = 0, before;
    size_t len;

    for (size_t i = 0; IS_ENABLED(CONFIG_SETTINGS) && i < ARRAY_SIZE(names); i++) {
        if (!read_record(i, &len)) {
            continue;
        }
        memcpy(names[i], record.name, sizeof(names[i]));
        if (skip) {
            printk("The saved function %s was not started because of this. Restart the board to try it "
                   "again, or remove it with: ! kill %s\n", record.name, record.name);
            continue;
        }
        left |= BIT(i);
    }
    /* One that reads a shared value can only be loaded after the one that writes it */
    do {
        before = left;
        for (size_t i = 0; i < ARRAY_SIZE(names); i++) {
            if ((left & BIT(i)) != 0 && restore(i, false)) {
                left &= ~BIT(i);
            }
        }
    } while (left != 0 && left != before);
    for (size_t i = 0; i < ARRAY_SIZE(names); i++) {
        if ((left & BIT(i)) != 0) {
            restore(i, true);
        }
    }
}
