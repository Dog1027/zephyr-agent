#include "rule_list.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/util.h>

#include "console.h"
#include "shell.h"

/* The place in the list is also that in flash. A name has up to two: a saved one and one that is not. */
static struct item {
    char name[FASM_MAX_NAME + 1]; /* empty: not used */
    char command[RULE_LIST_MAX_COMMAND + 1];
    bool saved;
    bool once; /* a saved one that runs and ends by itself */
} items[RULE_LIST_MAX];

static struct item *find(const char *name, bool saved)
{
    for (size_t i = 0; name[0] != '\0' && i < ARRAY_SIZE(items); i++) {
        if (items[i].saved == saved && strcmp(items[i].name, name) == 0) {
            return &items[i];
        }
    }
    return NULL;
}

/* Its place, or a free one */
static struct item *place_for(const char *name, bool saved)
{
    struct item *item = find(name, saved);

    for (size_t i = 0; item == NULL && i < ARRAY_SIZE(items); i++) {
        if (items[i].name[0] == '\0') {
            item = &items[i];
        }
    }
    /* The unsaved one is not needed any more when it is saved */
    return item == NULL && saved ? find(name, false) : item;
}

bool rule_list_has_room(const char *name, bool save)
{
    return place_for(name, save) != NULL;
}

const char *rule_list_saved_command(const char *name)
{
    const struct item *item = find(name, true);

    return item != NULL ? item->command : NULL;
}

const char *rule_list_command(const char *name)
{
    const struct item *item = find(name, false);

    return item != NULL ? item->command : rule_list_saved_command(name);
}

const char *rule_list_name(size_t i)
{
    const struct item *item = &items[i];

    return item->name[0] == '\0' || (item->saved && find(item->name, false) != NULL) ? NULL : item->name;
}

bool rule_list_has_call(const char *command, const char *function)
{
    const char *s = strstr(command, " do ");
    size_t len = strlen(function);

    for (; s != NULL && (s = strstr(s, function)) != NULL; s += len) {
        if (strchr(" ;", s[-1]) != NULL && (s[len] == '\0' || strchr(" ;", s[len]) != NULL)) {
            return true;
        }
    }
    return false;
}

/* --- In flash --- */

static int store(const struct item *item, bool keep)
{
    char key[16];

    if (!IS_ENABLED(CONFIG_SETTINGS)) { /* QEMU */
        return 0;
    }
    snprintf(key, sizeof(key), "rule/%d", (int)(item - items));
    return keep ? settings_save_one(key, item, offsetof(struct item, command) + strlen(item->command))
                : settings_delete(key);
}

int rule_list_add(const char *name, const char *command, bool save, bool once)
{
    struct item *item = place_for(name, save), *other = find(name, !save);
    bool same;
    int ret = 0;

    command += strspn(command, " \t");
    if (item == NULL || strlen(command) >= sizeof(item->command)) {
        return -ENOSPC;
    }
    same = item->saved && strcmp(item->command, command) == 0;
    snprintf(item->name, sizeof(item->name), "%s", name);
    strcpy(item->command, command);
    item->once = save && once;
    if (save && !same) {
        ret = store(item, true);
        item->saved = ret == 0;
    }
    if (other != NULL && other != item) {
        if (save) {
            memset(other, 0, sizeof(*other));
        }
        other->once = false; /* it does not run now */
    }
    return ret;
}

int rule_list_remove_unsaved(const char *name)
{
    struct item *item = find(name, false);

    if (item == NULL) {
        return -ENOENT;
    }
    memset(item, 0, sizeof(*item));
    return 0;
}

int rule_list_remove(const char *name)
{
    struct item *item = find(name, true);
    int ret = rule_list_remove_unsaved(name);

    if (item != NULL) {
        ret = store(item, false);
        if (ret == 0) {
            memset(item, 0, sizeof(*item));
        }
    }
    return ret;
}

void rule_list_forget_finished(void)
{
    struct runtime_info info;

    for (size_t i = 0; i < ARRAY_SIZE(items); i++) {
        struct item *item = &items[i];

        /* Other saved ones may just not have been started */
        if (item->name[0] == '\0' || (item->saved && !item->once) || runtime_find_rule(item->name, &info)) {
            continue;
        }
        item->once = false; /* only one attempt */
        if (!item->saved || store(item, false) == 0) {
            memset(item, 0, sizeof(*item));
        }
    }
}

bool rule_list_load(void)
{
    bool any = false;

    for (size_t i = 0; IS_ENABLED(CONFIG_SETTINGS) && i < ARRAY_SIZE(items); i++) {
        struct item *item = &items[i];
        char key[16];

        snprintf(key, sizeof(key), "rule/%d", (int)i);
        if (settings_load_one(key, item, offsetof(struct item, saved) - 1) > (ssize_t)offsetof(struct item, command)) {
            item->name[FASM_MAX_NAME] = '\0';
            item->saved = true;
            item->once = false;
            any = true;
        }
        else {
            memset(item, 0, sizeof(*item));
        }
    }
    return any;
}

void rule_list_start(void)
{
    static char command[RULE_LIST_MAX_COMMAND + 1];
    uint32_t left = 0, before;

    for (size_t i = 0; i < ARRAY_SIZE(items); i++) {
        left |= items[i].saved ? BIT(i) : 0;
    }
    console_set_unattended(true);
    /* One that reads a shared value can only start after the one that provides it */
    do {
        before = left;
        for (size_t i = 0; i < ARRAY_SIZE(items); i++) {
            if ((left & BIT(i)) == 0) {
                continue;
            }
            strcpy(command, items[i].command); /* starting it writes to the list */
            if (!shell_run(command, strlen(command), true).failed) {
                left &= ~BIT(i);
                printk("Started %s\n", items[i].name);
            }
        }
    } while (left != 0 && left != before);
    for (size_t i = 0; i < ARRAY_SIZE(items); i++) {
        if ((left & BIT(i)) != 0) {
            strcpy(command, items[i].command);
            printk("%s was not started: %s\n", items[i].name, shell_run(command, strlen(command), true).output);
        }
    }
    console_set_unattended(false);
}
