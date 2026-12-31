/* llm_request() over Wi-Fi */
#include "llm.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/net/http/client.h>
#include <zephyr/net/socket.h>

#include "chat_config.h"
#include "chat_wifi.h"
#include "console.h"

/* Local models may think for a long time before the first byte arrives */
#define TIMEOUT_MS (600 * MSEC_PER_SEC)
#define CANCEL_POLL K_MSEC(50)

struct url {
    char host[64];
    char port[6];
    char path[96];
};

struct transfer {
    llm_body_t body;
    int sock;
    char *response;
    size_t cap;
    size_t len;
    bool too_long;
    int status;
};

static bool parse_server(const char *server, const char *path, struct url *url)
{
    static const char scheme[] = "http://";
    const char *host, *end, *colon;
    size_t base_len;

    if (strncmp(server, scheme, sizeof(scheme) - 1) != 0) {
        return false;
    }
    host = server + sizeof(scheme) - 1;
    end = host + strcspn(host, "/");
    colon = memchr(host, ':', end - host);

    snprintf(url->port, sizeof(url->port), "%.*s", colon ? (int)(end - colon - 1) : 2,
        colon ? colon + 1 : "80");
    if (colon == NULL) {
        colon = end;
    }
    if (colon == host || (size_t)(colon - host) >= sizeof(url->host)) {
        return false;
    }
    snprintf(url->host, sizeof(url->host), "%.*s", (int)(colon - host), host);

    base_len = strlen(end);
    while (base_len > 0 && end[base_len - 1] == '/') {
        base_len--;
    }
    return snprintf(url->path, sizeof(url->path), "%.*s%s", (int)base_len, end, path)
        < (int)sizeof(url->path);
}

static int open_socket(const struct url *url)
{
    struct zsock_addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM };
    struct zsock_addrinfo *addr = NULL;
    int sock;

    if (zsock_getaddrinfo(url->host, url->port, &hints, &addr) != 0 || addr == NULL) {
        printk("Cannot find the host %s\n", url->host);
        return -EHOSTUNREACH;
    }
    sock = zsock_socket(addr->ai_family, addr->ai_socktype, IPPROTO_TCP);
    if (sock >= 0 && zsock_connect(sock, addr->ai_addr, addr->ai_addrlen) != 0) {
        int err = errno;

        zsock_close(sock);
        printk("Cannot connect to %s:%s (error %d). Is the LLM server running, and open to the local network?\n",
            url->host, url->port, err);
        sock = -err;
    }
    zsock_freeaddrinfo(addr);
    return sock;
}

/* http_client_req() blocks, so Ctrl-C is checked on the work queue: closing the
 * receiving side of the socket ends the wait.
 */
static struct {
    struct k_work_delayable work;
    int sock;
    volatile bool cancelled;
} canceller;

static void cancel_work_fn(struct k_work *work)
{
    ARG_UNUSED(work);

    if (console_cancelled()) {
        canceller.cancelled = true;
        zsock_shutdown(canceller.sock, ZSOCK_SHUT_RD);
        return;
    }
    k_work_schedule(&canceller.work, CANCEL_POLL);
}

static void cancel_start(int sock)
{
    k_work_init_delayable(&canceller.work, cancel_work_fn);
    canceller.sock = sock;
    canceller.cancelled = false;
    k_work_schedule(&canceller.work, CANCEL_POLL);
}

/* Returns true if the user pressed Ctrl-C */
static bool cancel_stop(void)
{
    struct k_work_sync sync;

    k_work_cancel_delayable_sync(&canceller.work, &sync);
    return canceller.cancelled;
}

/* Overload and problems of the server itself; other codes mean that the request
 * is wrong and would fail again.
 */
static bool is_temporary(int status)
{
    return status == 408 || status == 429 || status >= 500;
}

static int send_all(void *arg, const char *data, size_t len)
{
    const struct transfer *t = arg;

    while (len > 0) {
        ssize_t n = zsock_send(t->sock, data, len, 0);

        if (n < 0) {
            return -errno;
        }
        data += n;
        len -= (size_t)n;
    }
    return 0;
}

static int send_body(int sock, struct http_request *req, void *user_data)
{
    struct transfer *t = user_data;
    struct mj_out out;
    int ret;

    ARG_UNUSED(sock);
    ARG_UNUSED(req);

    mj_out_init(&out, send_all, t);
    t->body(&out);
    ret = mj_out_finish(&out);
    return ret != 0 ? ret : (int)out.total;
}

static int on_response(struct http_response *rsp, enum http_final_call final, void *user_data)
{
    struct transfer *t = user_data;

    ARG_UNUSED(final);

    t->status = rsp->http_status_code;
    if (rsp->body_frag_len > 0) {
        size_t n = MIN(rsp->body_frag_len, t->cap - 1 - t->len);

        memcpy(t->response + t->len, rsp->body_frag_start, n);
        t->len += n;
        t->too_long |= n < rsp->body_frag_len;
    }
    return 0;
}

int llm_request(const char *path, llm_body_t body, char *response, size_t cap)
{
    static uint8_t recv_buf[1024];
    static struct url url;
    struct transfer t = { .body = body, .response = response, .cap = cap };
    struct http_request req = {
        .method = body != NULL ? HTTP_POST : HTTP_GET,
        .protocol = "HTTP/1.1",
        .response = on_response,
        .recv_buf = recv_buf,
        .recv_buf_len = sizeof(recv_buf),
    };
    int ret;

    if (!chat_wifi_is_connected()) {
        printk("Wi-Fi is not connected: set it with /wifi, or see /status.\n");
        return chat_config.ssid[0] != '\0' ? LLM_E_TEMPORARY : -ENETDOWN;
    }
    if (!parse_server(chat_config.server, path, &url)) {
        printk("Set the server first, for example: /server http://192.168.1.10:52625/v1\n");
        return -EINVAL;
    }
    req.url = url.path;
    req.host = url.host;
    req.port = url.port;

    if (body != NULL) {
        struct mj_out count;

        mj_out_init(&count, NULL, NULL);
        body(&count);
        req.content_type_value = "application/json";
        req.payload_len = count.total;
        req.payload_cb = send_body;
    }

    t.sock = open_socket(&url);
    if (t.sock < 0) {
        return LLM_E_TEMPORARY;
    }
    cancel_start(t.sock);
    ret = http_client_req(t.sock, &req, TIMEOUT_MS, &t);
    if (cancel_stop()) {
        ret = LLM_E_CANCELLED;
    }
    zsock_close(t.sock);
    response[t.len] = '\0';

    if (ret == LLM_E_CANCELLED) {
        return ret;
    }
    if (ret == -ETIMEDOUT) {
        printk("No answer from the LLM for %d s\n", (int)(TIMEOUT_MS / MSEC_PER_SEC));
        return ret;
    }
    if (ret < 0 || t.status == 0) {
        printk("Connection lost (error %d)\n", ret);
        return LLM_E_TEMPORARY;
    }
    if (t.status != 200) {
        printk("The server answered HTTP %d: %.200s\n", t.status, response);
        return is_temporary(t.status) ? LLM_E_TEMPORARY : -EIO;
    }
    if (t.too_long) {
        printk("The answer of the LLM is too long\n");
        return -EMSGSIZE;
    }
    return (int)t.len;
}
