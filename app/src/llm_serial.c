/* llm_request() for QEMU, which has no Wi-Fi: tests/qemu/chat.py reads the
 * request from the serial port and writes back "<length>\n<body>". Length 0 stands
 * for a broken connection, Ctrl-C cancels.
 */
#include "llm.h"

#include <errno.h>
#include <stdlib.h>

#include <zephyr/kernel.h>

#include "console.h"

static int print(void *arg, const char *data, size_t len)
{
    ARG_UNUSED(arg);
    printk("%.*s", (int)len, data);
    return 0;
}

int llm_request(const char *path, llm_body_t body, char *response, size_t cap)
{
    struct mj_out out;
    size_t len = 0;
    uint8_t c;

    mj_out_init(&out, NULL, NULL);
    if (body != NULL) {
        body(&out);
    }
    printk("\n@@LLM %s %u\n", path, (unsigned int)out.total);
    mj_out_init(&out, print, NULL);
    if (body != NULL) {
        body(&out);
    }
    mj_out_finish(&out);
    printk("\n@@END\n");

    while ((c = console_getc()) != '\n') {
        if (c == CONSOLE_CTRL_C) {
            return LLM_E_CANCELLED;
        }
        len = len * 10 + (c - '0');
    }
    for (size_t i = 0; i < len; i++) {
        c = console_getc();
        if (i < cap - 1) {
            response[i] = (char)c;
        }
    }
    response[MIN(len, cap - 1)] = '\0';
    if (len == 0) {
        printk("Connection lost\n");
        return LLM_E_TEMPORARY;
    }
    if (len >= cap) {
        printk("The answer of the LLM is too long\n");
        return -EMSGSIZE;
    }
    return (int)len;
}
