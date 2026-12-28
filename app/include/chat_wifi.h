#ifndef CHAT_WIFI_H
#define CHAT_WIFI_H

#include <stdbool.h>

void chat_wifi_init(void);
/* (Re)connect with the settings in config; continues in the background */
void chat_wifi_connect(void);
/* Connected and has an IP address */
bool chat_wifi_is_connected(void);
void chat_wifi_print_status(void);

#endif
