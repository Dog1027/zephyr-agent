#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>

#include "chat_config.h"
#include "chat_wifi.h"
#include "console.h"
#include "llm.h"
#include "nsi_main.h"

struct chat_config chat_config;

bool chat_wifi_is_connected(void)
{
    return true;
}

bool console_cancelled(void)
{
    return false;
}

/* Longer than all buffers on the way; the server compares it */
static void body(struct mj_out *out)
{
    mj_raw(out, "[");
    for (int i = 0; i < 3000; i++) {
        mj_quoted(out, "\u4e2d\u6587 \"x\"\n");
        mj_raw(out, ",");
    }
    mj_raw(out, "0]");
}

static void request(const char *server, const char *path, llm_body_t write)
{
    static char response[16384];
    int ret;

    strcpy(chat_config.server, server);
    ret = llm_request(path, write, response, sizeof(response));
    printk("RESULT %s%s %d", server, path, ret);
    if (ret >= 0) {
        uint32_t sum = 0;

        for (int i = 0; i < ret; i++) {
            sum = sum * 31 + (uint8_t)response[i];
        }
        printk(" %u", (unsigned int)sum);
    }
    printk("\n");
}

int main(void)
{
    static const char base[] = "http://127.0.0.1:18080/v1/";

    request(base, "/models", NULL);
    request(base, "/length", body);
    request(base, "/chunked", body);
    request(base, "/slow", body);
    request(base, "/close", body);
    request(base, "/error", body);
    request(base, "/busy", body);
    request(base, "/large", body);
    request(base, "/drop", body);
    request("http://127.0.0.1:18081", "/refused", body);
    request("https://127.0.0.1", "/tls", body);
    nsi_exit(0);
    return 0;
}
