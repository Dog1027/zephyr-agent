/* Settings of the chat, stored in flash */
#ifndef CHAT_CONFIG_H
#define CHAT_CONFIG_H

struct chat_config {
    char ssid[33];
    char password[65];
    char server[96]; /* http://host:port/v1 */
    char model[64];
    char timezone[8]; /* +8, empty if the user has not set it */
};

extern struct chat_config chat_config;

int chat_config_load(void);
/* Saves all fields. The password is stored as plain text. */
int chat_config_save(void);

#endif
