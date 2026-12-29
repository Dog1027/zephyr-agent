#include "chat_wifi.h"

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/net/net_event.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/wifi_mgmt.h>

#include "chat_config.h"

#define RETRY_DELAY K_SECONDS(5)

static struct net_mgmt_event_callback wifi_cb;
static struct net_mgmt_event_callback ip_cb;
static volatile bool associated;
static volatile bool has_ip;
static volatile int last_error;

static void connect_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(connect_work, connect_work_fn);

static void connect_work_fn(struct k_work *work)
{
    struct wifi_connect_req_params params = {
        .ssid = (const uint8_t *)chat_config.ssid,
        .ssid_length = (uint8_t)strlen(chat_config.ssid),
        .psk = (const uint8_t *)chat_config.password,
        .psk_length = (uint8_t)strlen(chat_config.password),
        .security = chat_config.password[0] != '\0' ? WIFI_SECURITY_TYPE_PSK : WIFI_SECURITY_TYPE_NONE,
        .channel = WIFI_CHANNEL_ANY,
        .band = WIFI_FREQ_BAND_2_4_GHZ,
        .mfp = WIFI_MFP_OPTIONAL,
        .timeout = SYS_FOREVER_MS,
    };
    int ret;

    ARG_UNUSED(work);

    if (chat_config.ssid[0] == '\0' || associated) {
        return;
    }
    ret = net_mgmt(NET_REQUEST_WIFI_CONNECT, net_if_get_first_wifi(), &params, sizeof(params));
    if (ret != 0) {
        last_error = ret;
        k_work_schedule(&connect_work, RETRY_DELAY);
    }
}

static void on_wifi_event(struct net_mgmt_event_callback *cb, uint64_t event, struct net_if *iface)
{
    ARG_UNUSED(iface);

    if (event == NET_EVENT_WIFI_CONNECT_RESULT) {
        last_error = ((const struct wifi_status *)cb->info)->status;
        associated = last_error == 0;
        if (associated) {
            return; /* the driver starts DHCP */
        }
    }
    else {
        associated = false;
        has_ip = false;
    }
    k_work_schedule(&connect_work, RETRY_DELAY);
}

static void on_ip_event(struct net_mgmt_event_callback *cb, uint64_t event, struct net_if *iface)
{
    ARG_UNUSED(cb);
    ARG_UNUSED(event);
    ARG_UNUSED(iface);
    has_ip = true;
}

void chat_wifi_init(void)
{
    net_mgmt_init_event_callback(&wifi_cb, on_wifi_event,
        NET_EVENT_WIFI_CONNECT_RESULT | NET_EVENT_WIFI_DISCONNECT_RESULT);
    net_mgmt_add_event_callback(&wifi_cb);
    net_mgmt_init_event_callback(&ip_cb, on_ip_event, NET_EVENT_IPV4_DHCP_BOUND);
    net_mgmt_add_event_callback(&ip_cb);
}

void chat_wifi_connect(void)
{
    if (associated) {
        /* The disconnect event starts the new connection */
        net_mgmt(NET_REQUEST_WIFI_DISCONNECT, net_if_get_first_wifi(), NULL, 0);
    }
    last_error = 0;
    k_work_reschedule(&connect_work, K_MSEC(200));
}

bool chat_wifi_is_connected(void)
{
    return associated && has_ip;
}

void chat_wifi_print_status(void)
{
    if (chat_config.ssid[0] == '\0') {
        printk("Wi-Fi: not set, use /wifi <name>\n");
    }
    else if (chat_wifi_is_connected()) {
        struct net_if *iface = net_if_get_first_wifi();
        const struct net_in_addr *addr = net_if_ipv4_get_global_addr(iface, NET_ADDR_PREFERRED);
        char ip[NET_IPV4_ADDR_LEN] = "?";

        if (addr != NULL) {
            net_addr_ntop(NET_AF_INET, addr, ip, sizeof(ip));
        }
        printk("Wi-Fi: connected to %s, IP %s\n", chat_config.ssid, ip);
    }
    else if (associated) {
        printk("Wi-Fi: connected to %s, waiting for an IP address\n", chat_config.ssid);
    }
    else if (last_error != 0) {
        printk("Wi-Fi: cannot connect to %s (%s, code %d), still trying\n", chat_config.ssid,
            last_error == WIFI_STATUS_CONN_WRONG_PASSWORD ? "wrong password"
                : last_error == WIFI_STATUS_CONN_AP_NOT_FOUND ? "network not found, only 2.4 GHz is supported"
                                                              : "connection failed",
            last_error);
    }
    else {
        printk("Wi-Fi: connecting to %s\n", chat_config.ssid);
    }
}
