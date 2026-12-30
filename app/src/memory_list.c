#include "memory_list.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <zephyr/settings/settings.h>
#include <zephyr/sys/util.h>

static struct memory memories[MEMORY_MAX];

/* An empty name deletes it */
static int save(size_t i, const struct memory *m)
{
    int ret = 0;

    if (IS_ENABLED(CONFIG_SETTINGS)) { /* not in QEMU */
        char key[16];

        snprintf(key, sizeof(key), "memory/%u", (unsigned int)i);
        ret = m->name[0] != '\0'
            ? settings_save_one(key, m, offsetof(struct memory, text) + strlen(m->text))
            : settings_delete(key);
    }
    if (ret == 0) {
        memories[i] = *m;
    }
    return ret;
}

void memory_list_load(void)
{
    for (size_t i = 0; IS_ENABLED(CONFIG_SETTINGS) && i < MEMORY_MAX; i++) {
        struct memory m = { 0 };
        char key[16];

        snprintf(key, sizeof(key), "memory/%u", (unsigned int)i);
        if (settings_load_one(key, &m, sizeof(m)) > (ssize_t)offsetof(struct memory, text)) {
            m.name[MEMORY_MAX_NAME] = '\0';
            m.text[MEMORY_MAX_TEXT] = '\0';
            memories[i] = m;
        }
    }
}

const struct memory *memory_list_get(size_t i)
{
    return memories[i].name[0] != '\0' ? &memories[i] : NULL;
}

/* MEMORY_MAX if there is none. An empty name finds an unused one. */
static size_t find(const char *name)
{
    size_t i = 0;

    while (i < MEMORY_MAX && strcasecmp(memories[i].name, name) != 0) {
        i++;
    }
    return i;
}

int memory_list_add(const char *name, const char *text, struct memory *forgotten)
{
    struct memory m = { 0 };
    size_t i = find(name), oldest = 0;

    *forgotten = m;
    for (size_t k = 0; k < MEMORY_MAX; k++) {
        if (memories[k].number < memories[oldest].number) {
            oldest = k;
        }
        m.number = MAX(m.number, memories[k].number + 1);
    }
    if (i == MEMORY_MAX) {
        i = find("");
    }
    if (i == MEMORY_MAX) {
        i = oldest;
        *forgotten = memories[i];
    }
    snprintf(m.name, sizeof(m.name), "%s", name);
    snprintf(m.text, sizeof(m.text), "%s", text);
    return save(i, &m);
}

int memory_list_remove(const char *name)
{
    static const struct memory unused;
    size_t i = find(name);

    return i == MEMORY_MAX || name[0] == '\0' ? -ENOENT : save(i, &unused);
}
