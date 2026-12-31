#include "llm_debug.h"

#include <string.h>

#include <zephyr/kernel.h>

#include "history.h"
#include "llm_tool.h"

static enum llm_debug_mode mode;

void llm_debug_set(enum llm_debug_mode new_mode)
{
    mode = new_mode;
}

static int print_raw(void *arg, const char *data, size_t len)
{
    ARG_UNUSED(arg);
    printk("%.*s", (int)len, data);
    return 0;
}

static void print_text(const char *title, struct mj value, char *buf, size_t cap)
{
    int len = mj_string(value, buf, cap);

    if (len > 0) {
        printk("--- %s ---\n%s\n", title, buf);
    }
    else if (len < 0 && mj_is_string(value)) {
        printk("--- %s ---\n(too long, use /debug raw)\n", title);
    }
}

/* Everything after the last answer has not been sent before. Two passes: find it, then
 * print it.
 */
static void print_new_messages(char *buf, size_t cap)
{
    size_t len, pos, new_from = 0;
    const char *json = history_json(&len);

    for (int pass = 0; pass < 2; pass++) {
        for (pos = new_from; pos < len;) {
            struct mj m = mj_parse(json + pos + 1, len - pos - 1);
            char role[12];

            if (m.s == NULL) {
                break;
            }
            pos = (size_t)(m.s + m.len - json);
            mj_string(mj_get(m, "role"), role, sizeof(role));
            if (pass == 1) {
                print_text("sent", mj_get(m, "content"), buf, cap);
            }
            else if (strcmp(role, "assistant") == 0) {
                new_from = pos;
            }
        }
    }
}

void llm_debug_request(llm_body_t body, char *buf, size_t cap)
{
    struct mj_out out;

    if (mode == LLM_DEBUG_ON) {
        print_new_messages(buf, cap);
    }
    else if (mode == LLM_DEBUG_RAW) {
        printk("\n--- sent ---\n");
        mj_out_init(&out, print_raw, NULL);
        body(&out);
        mj_out_finish(&out);
        printk("\n");
    }
}

void llm_debug_response(const char *response, size_t len, int64_t ms, char *buf, size_t cap)
{
    struct mj root = mj_parse(response, len);
    struct mj choice = mj_at(mj_get(root, "choices"), 0);
    struct mj message = mj_get(choice, "message");
    struct mj calls = mj_get(message, "tool_calls");
    struct mj usage = mj_get(root, "usage");
    int32_t in = 0, out = 0;
    char reason[16];

    if (mode == LLM_DEBUG_OFF) {
        return;
    }
    if (mode == LLM_DEBUG_RAW) {
        printk("--- received ---\n");
        print_raw(NULL, response, len);
        printk("\n");
    }
    else {
        print_text("reasoning", mj_get(message, "reasoning_content"), buf, cap);
        print_text("answer", mj_get(message, "content"), buf, cap);
        for (size_t i = 0; mj_at(calls, i).s != NULL; i++) {
            printk("--- commands ---\n%s\n", llm_tool_command(mj_at(calls, i), buf, cap) >= 0 ? buf : "?");
        }
    }
    mj_int(mj_get(usage, "prompt_tokens"), &in);
    mj_int(mj_get(usage, "completion_tokens"), &out);
    mj_string(mj_get(choice, "finish_reason"), reason, sizeof(reason));
    printk("--- %d.%d s, %d tokens in, %d tokens out, finish reason %s ---\n", (int)(ms / 1000),
        (int)(ms % 1000 / 100), (int)in, (int)out, reason[0] != '\0' ? reason : "?");
}
