#include "chat_config.h"

#include <string.h>

#include <zephyr/settings/settings.h>
#include <zephyr/sys/util.h>

struct chat_config chat_config;

#ifdef CONFIG_SETTINGS

static const struct {
    const char *name;
    char *value;
    size_t size;
} items[] = {
    { "chat/ssid", chat_config.ssid, sizeof(chat_config.ssid) },
    { "chat/password", chat_config.password, sizeof(chat_config.password) },
    { "chat/server", chat_config.server, sizeof(chat_config.server) },
    { "chat/model", chat_config.model, sizeof(chat_config.model) },
    { "chat/timezone", chat_config.timezone, sizeof(chat_config.timezone) },
};

int chat_config_load(void)
{
    int ret = settings_subsys_init();

    if (ret != 0) {
        return ret;
    }
    for (size_t i = 0; i < ARRAY_SIZE(items); i++) {
        ssize_t n = settings_load_one(items[i].name, items[i].value, items[i].size - 1);

        items[i].value[n > 0 ? n : 0] = '\0';
    }
    return 0;
}

int chat_config_save(void)
{
    for (size_t i = 0; i < ARRAY_SIZE(items); i++) {
        size_t len = strlen(items[i].value);
        int ret = len > 0 ? settings_save_one(items[i].name, items[i].value, len)
                          : settings_delete(items[i].name);

        if (ret != 0) {
            return ret;
        }
    }
    return 0;
}

#else /* QEMU */

int chat_config_load(void)
{
    return 0;
}

int chat_config_save(void)
{
    return 0;
}

#endif
