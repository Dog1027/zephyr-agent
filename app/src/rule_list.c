#include "rule_list.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/util.h>

#include "console.h"
#include "runtime.h"
#include "shell.h"

/* The place in the list is also that in flash */
static struct item {
    char name[FASM_MAX_NAME + 1]; /* empty: not used */
    char command[RULE_LIST_MAX_COMMAND + 1];
    bool saved;
    bool changed; /* since then */
} items[RUNTIME_MAX_RULES];

static struct item *find(const char *name)
{
    for (size_t i = 0; name[0] != '\0' && i < ARRAY_SIZE(items); i++) {
        if (strcmp(items[i].name, name) == 0) {
            return &items[i];
        }
    }
    return NULL;
}

bool rule_list_add(const char *name, const char *command)
{
    struct item *item = find(name);
    struct runtime_info info;

    /* Rules may end by themselves, so those without one that runs are free */
    for (size_t i = 0; item == NULL && i < ARRAY_SIZE(items); i++) {
        if (!items[i].saved && !runtime_find(items[i].name, &info)) {
            item = &items[i];
            memset(item, 0, sizeof(*item));
        }
    }
    command += strspn(command, " \t");
    if (item == NULL || strlen(command) >= sizeof(item->command)) {
        return false;
    }
    item->changed |= item->saved && strcmp(item->command, command) != 0;
    snprintf(item->name, sizeof(item->name), "%s", name);
    strcpy(item->command, command);
    return true;
}

const char *rule_list_command(const char *name)
{
    const struct item *item = find(name);

    return item != NULL ? item->command : NULL;
}

enum rule_state rule_list_state(const char *name)
{
    const struct item *item = find(name);

    return item == NULL || !item->saved ? RULE_NOT_SAVED : item->changed ? RULE_CHANGED : RULE_SAVED;
}

const char *rule_list_name(size_t i)
{
    return items[i].name[0] != '\0' ? items[i].name : NULL;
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

int rule_list_save(const char *name)
{
    struct item *item = find(name);
    int ret;

    if (item == NULL) {
        return -ENOENT;
    }
    ret = store(item, true);
    if (ret == 0) {
        item->saved = true;
        item->changed = false;
    }
    return ret;
}

int rule_list_remove(const char *name)
{
    struct item *item = find(name);
    int ret;

    if (item == NULL) {
        return -ENOENT;
    }
    ret = item->saved ? store(item, false) : 0;
    if (ret == 0) {
        memset(item, 0, sizeof(*item));
    }
    return ret;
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
