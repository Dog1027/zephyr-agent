#include "history.h"

#include <errno.h>
#include <string.h>

#include <zephyr/sys/util.h>

#define SIZE      20480
#define RESERVE   256 /* only for history_add_note() */
#define MAX_TURNS 32

static char data[SIZE];
static size_t used;
static size_t limit;
static size_t turns[MAX_TURNS]; /* where they start */
static size_t num_turns;

/* The message being added */
static struct mj_out out;
static size_t msg_start;

static void drop_oldest_turn(void)
{
    size_t n = turns[1];

    used -= n;
    msg_start -= n;
    memmove(data, data + n, used);
    num_turns--;
    for (size_t i = 0; i < num_turns; i++) {
        turns[i] = turns[i + 1] - n;
    }
}

static int append(void *arg, const char *s, size_t len)
{
    ARG_UNUSED(arg);

    while (used + len > limit) {
        if (num_turns <= 1) {
            return -ENOMEM;
        }
        drop_oldest_turn();
    }
    memcpy(data + used, s, len);
    used += len;
    return 0;
}

void history_begin_turn(void)
{
    if (num_turns == MAX_TURNS) {
        drop_oldest_turn();
    }
    turns[num_turns++] = used;
}

void history_cancel_turn(void)
{
    used = turns[--num_turns];
}

void history_reset(void)
{
    used = 0;
    num_turns = 0;
}

struct mj_out *history_begin(const char *role)
{
    msg_start = used;
    limit = SIZE - RESERVE;
    mj_out_init(&out, append, NULL);
    mj_raw(&out, ",{\"role\":\"");
    mj_raw(&out, role);
    mj_raw(&out, "\",\"content\":\"");
    return &out;
}

int history_end(void)
{
    int ret;

    mj_raw(&out, "\"}");
    ret = mj_out_finish(&out);
    if (ret != 0) {
        used = msg_start;
    }
    return ret;
}

int history_add_calls(const char *content, struct mj calls)
{
    int ret;

    mj_text(history_begin("assistant"), content);
    mj_raw(&out, "\",\"tool_calls\":");
    mj_raw_n(&out, calls.s, calls.len);
    mj_raw(&out, "}");
    ret = mj_out_finish(&out);
    if (ret != 0) {
        used = msg_start;
    }
    return ret;
}

struct mj_out *history_begin_result(struct mj call_id)
{
    msg_start = used;
    limit = SIZE - RESERVE;
    mj_out_init(&out, append, NULL);
    mj_raw(&out, ",{\"role\":\"tool\",\"tool_call_id\":");
    if (mj_is_string(call_id)) {
        mj_raw_n(&out, call_id.s, call_id.len);
    }
    else {
        mj_raw(&out, "\"\"");
    }
    mj_raw(&out, ",\"content\":\"");
    return &out;
}

int history_add(const char *role, const char *content)
{
    mj_text(history_begin(role), content);
    return history_end();
}

void history_add_note(const char *role, const char *content)
{
    struct mj_out *o = history_begin(role);

    limit = SIZE;
    mj_text(o, content);
    history_end();
}

bool history_contains(const char *text)
{
    size_t len = strlen(text);

    for (size_t i = 0; i + len <= used; i++) {
        if (memcmp(data + i, text, len) == 0) {
            return true;
        }
    }
    return false;
}

const char *history_json(size_t *len)
{
    *len = used;
    return data;
}
