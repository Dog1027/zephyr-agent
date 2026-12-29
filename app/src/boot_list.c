#include "boot_list.h"

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/util.h>

#include "console.h"
#include "shell.h"

#define KEY "boot/list"

static char list[1024]; /* each line ends with \n */

static int save(const char *new_list)
{
    size_t len = strlen(new_list);
    int ret = 0;

    if (IS_ENABLED(CONFIG_SETTINGS)) { /* not in QEMU */
        ret = len > 0 ? settings_save_one(KEY, new_list, len) : settings_delete(KEY);
    }
    if (ret == 0) {
        memcpy(list, new_list, len + 1);
    }
    return ret;
}

void boot_list_load(void)
{
    if (IS_ENABLED(CONFIG_SETTINGS)) {
        ssize_t len = settings_load_one(KEY, list, sizeof(list) - 1);

        list[len > 0 ? len : 0] = '\0';
    }
}

const char *boot_list(void)
{
    return list;
}

int boot_list_add(const char *command)
{
    static char new_list[sizeof(list)];
    size_t used = strlen(list), len = strlen(command);

    if (used + len + 2 > sizeof(list)) {
        return -ENOSPC;
    }
    memcpy(new_list, list, used);
    memcpy(new_list + used, command, len);
    strcpy(new_list + used + len, "\n");
    return save(new_list);
}

int boot_list_remove(size_t line)
{
    static char new_list[sizeof(list)];
    const char *start = list, *next;

    while (line > 1 && *start != '\0') {
        start = strchr(start, '\n') + 1;
        line--;
    }
    if (line == 0 || *start == '\0') {
        return -ENOENT;
    }
    next = strchr(start, '\n') + 1;
    memcpy(new_list, list, (size_t)(start - list));
    strcpy(new_list + (start - list), next);
    return save(new_list);
}

void boot_list_run(void)
{
    console_set_unattended(true);
    for (const char *line = list; *line != '\0'; line = strchr(line, '\n') + 1) {
        size_t len = strcspn(line, "\n");

        printk("At boot: %.*s\n", (int)len, line);
        printk("%s\n", shell_run(line, len, true).output);
    }
    console_set_unattended(false);
}
