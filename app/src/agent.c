#include "agent.h"

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "chat_config.h"
#include "commands/commands.h"
#include "console.h"
#include "history.h"
#include "llm.h"
#include "llm_debug.h"
#include "minijson.h"
#include "prompt.h"
#include "shell.h"

#define RESPONSE_SIZE 40960 /* FLM lists all its models: 32 KB */
#define TEXT_SIZE     16384
#define MAX_ROUNDS    10 /* LLM requests per message of the user */
#define MAX_BAD       2 /* empty or cut off answers in a row */
#define MAX_REPEATED  2 /* times a failed command is run again unchanged */

static char response[RESPONSE_SIZE];
/* Decoded text of the current response */
static char text[TEXT_SIZE];

struct turn {
    bool changed; /* a command changed the board */
    bool refused; /* the user refused a command */
    int bad; /* empty or cut off answers in a row */
    /* Commands that failed since the board was last changed */
    uint32_t failed[8];
    size_t num_failed;
    int repeated; /* how often one of them was run again */
};

/* --- Requests --- */

static void write_body(struct mj_out *out)
{
    size_t len;
    const char *messages = history_json(&len);

    mj_raw(out, "{\"model\":");
    mj_quoted(out, chat_config.model);
    mj_raw(out, ",\"stream\":false,\"temperature\":0.2,\"max_tokens\":4096,\"messages\":["
                  "{\"role\":\"system\",\"content\":\"");
    prompt_write(out);
    mj_raw(out, "\"}");
    mj_raw_n(out, messages, len);
    mj_raw(out, "]}");
}

/* Trying again is safe: commands only run after a complete response */
static int request_with_retry(void)
{
    static const int wait_s[] = { 2, 5, 10 };
    int ret;

    for (size_t i = 0;; i++) {
        ret = llm_request("/chat/completions", write_body, response, sizeof(response));
        if (ret != LLM_E_TEMPORARY || i == ARRAY_SIZE(wait_s)) {
            return ret;
        }
        printk("%d 秒後重試（%d/%d），按 Ctrl-C 取消\n", wait_s[i], (int)i + 1,
            (int)ARRAY_SIZE(wait_s));
        for (int ms = 0; ms < wait_s[i] * 1000; ms += 50) {
            if (console_cancelled()) {
                return LLM_E_CANCELLED;
            }
            k_msleep(50);
        }
    }
}

static int request(void)
{
    int64_t start = k_uptime_get();
    int ret;

    llm_debug_request(write_body, text, sizeof(text));
    printk("...\r");
    ret = request_with_retry();
    if (ret >= 0) {
        llm_debug_response(response, (size_t)ret, k_uptime_get() - start, text, sizeof(text));
    }
    return ret;
}

/* With the state of the board: saves a request, and models that do not think of asking for
 * it still know the real values.
 */
static int add_user_message(const char *content)
{
    static const char status[] = "$ status";
    struct shell_result result = shell_run(status, strlen(status), false);
    struct mj_out *out = history_begin("user");

    mj_text(out, "[");
    mj_text(out, result.output);
    mj_text(out, "]\n\n");
    mj_text(out, content);
    return history_end();
}

/* --- Commands in the answer --- */

/* FNV-1a */
static uint32_t hash(uint32_t h, const char *s, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        h = (h ^ (uint8_t)s[i]) * 16777619U;
    }
    return h;
}

static bool failed_before(const struct turn *turn, uint32_t id)
{
    for (size_t i = 0; i < MIN(turn->num_failed, ARRAY_SIZE(turn->failed)); i++) {
        if (turn->failed[i] == id) {
            return true;
        }
    }
    return false;
}

/* Runs a command, or a program without one, and adds the output to the conversation */
static int run_command(struct turn *turn, const char *cmd, size_t len)
{
    static const char repeated[] =
        "error: this is exactly the same as a command that failed before, so it was not tried again. "
        "Read that error and change the part it names";
    struct shell_result result = { .output = repeated };
    uint32_t id = hash(2166136261U, cmd, len);
    const char *line = *cmd == '$' ? cmd : "$ func load";
    size_t line_len = *cmd == '$' ? MIN(len, strcspn(cmd, "\r\n")) : strlen(line);
    struct mj_out *out;

    printk("  %.*s\n", (int)line_len, line);
    if (failed_before(turn, id)) {
        turn->repeated++;
    }
    else {
        result = shell_run(cmd, len, history_contains(COMMAND_MANUAL_TITLE));
        if (result.changed) {
            turn->num_failed = 0; /* the same command may work now */
        }
        else if (result.failed) {
            turn->failed[turn->num_failed++ % ARRAY_SIZE(turn->failed)] = id;
        }
    }
    turn->changed |= result.changed;
    turn->refused |= result.refused;
    printk("  %s\n", strstr(result.output, COMMAND_MANUAL_TITLE) != NULL ? "（組語手冊）" : result.output);

    out = history_begin("user");
    mj_text_n(out, line, line_len);
    mj_text(out, "\n");
    mj_text(out, result.output);
    return history_end();
}

static int run_commands(struct turn *turn, const char *content)
{
    bool knew_manual = history_contains(COMMAND_MANUAL_TITLE);
    size_t len = 0;
    int ret = 0;

    for (const char *cmd = shell_find(content, &len); cmd != NULL;
        cmd = shell_find(cmd + len, &len)) {
        ret = run_command(turn, cmd, len);
        if (ret != 0 || turn->refused || turn->repeated >= MAX_REPEATED) {
            break;
        }
        if (!knew_manual && history_contains(COMMAND_MANUAL_TITLE)) {
            break; /* the rest was written without the manual */
        }
    }
    return ret;
}

/* --- Answers ---
 *
 * These return 1 to continue with another request, 0 if the turn is finished, or an error.
 */

/* Nothing of an incomplete answer may be executed */
static int handle_bad_answer(struct turn *turn, bool cut_off)
{
    int ret;

    turn->bad++;
    printk(cut_off ? "（LLM 的回答太長被截斷，沒有執行其中的動作）\n" : "（LLM 沒有回答）\n");
    if (turn->bad == MAX_BAD) {
        printk("請換個說法再試一次。\n");
        return -ENODATA;
    }
    ret = history_add("user", cut_off
            ? "Your answer was cut off at the length limit and nothing of it was executed. Think "
              "less and answer shorter."
            : "Your answer was empty. Answer the user or run a command.");
    return ret != 0 ? ret : 1;
}

/* Decides whether the LLM gets the output of its commands */
static int after_commands(const struct turn *turn)
{
    const char *answer;

    if (turn->refused) {
        /* No further request: the LLM would only ask for the same again */
        answer = "已取消。想怎麼改？";
    }
    else if (turn->repeated >= MAX_REPEATED) {
        /* Kept in the history, so that the user can give a hint */
        answer = "同樣的錯誤一直重複，我先停下來。可以換個說法，或告訴我要改哪裡。";
    }
    else {
        return 1;
    }
    printk("%s\n", answer);
    return history_add("assistant", answer);
}

/* In the last round, commands are not allowed any more */
static int handle_content(struct turn *turn, char *content, bool last)
{
    size_t len = 0;
    const char *first = shell_find(content, &len);
    const char *program, *end = content;
    int ret;

    if (first == NULL) {
        printk("%s\n", content);
        ret = history_add("assistant", content);
        program = last ? NULL : shell_find_program(content, &len);
        if (ret != 0 || program == NULL) {
            return ret;
        }
        ret = run_command(turn, program, len);
        return ret != 0 ? ret : after_commands(turn);
    }

    printk("%.*s", (int)(first - content), content);
    if (last) {
        return -ELOOP;
    }
    /* Without what follows the last command: often output that the LLM made up */
    for (const char *cmd = first; cmd != NULL; cmd = shell_find(end, &len)) {
        end = cmd + len;
    }
    content[end - content] = '\0';
    ret = history_add("assistant", content);
    ret = ret != 0 ? ret : run_commands(turn, content);
    return ret != 0 ? ret : after_commands(turn);
}

/* Some models put their reasoning into the answer */
static char *without_thinking(char *s)
{
    char *end = strstr(s, "</think>");

    if (end != NULL) {
        s = end + strlen("</think>");
    }
    while (*s == ' ' || *s == '\n' || *s == '\r') {
        s++;
    }
    return s;
}

static int handle_response(struct turn *turn, size_t len, bool last)
{
    struct mj choice = mj_at(mj_get(mj_parse(response, len), "choices"), 0);
    struct mj message = mj_get(choice, "message");
    char *content;
    char reason[16];

    if (message.s == NULL) {
        printk("看不懂 LLM 的回應：%.200s\n", response);
        return -EBADMSG;
    }

    /* Not every server gives a reason, but if it does, it must be a normal end */
    mj_string(mj_get(choice, "finish_reason"), reason, sizeof(reason));
    if (reason[0] != '\0' && strcmp(reason, "stop") != 0) {
        return handle_bad_answer(turn, true);
    }
    mj_string(mj_get(message, "content"), text, sizeof(text));
    content = without_thinking(text);
    if (content[0] == '\0') {
        return handle_bad_answer(turn, false);
    }
    turn->bad = 0;
    return handle_content(turn, content, last);
}

/* --- Conversation --- */

static int run_turn(struct turn *turn, const char *user_text)
{
    int ret = add_user_message(user_text);

    for (int round = 1; ret == 0; round++) {
        bool last = round == MAX_ROUNDS;

        if (last) {
            ret = history_add("user", "This is the last step: no more commands. Tell the user what was "
                                      "done and what was not.");
            if (ret != 0) {
                return ret;
            }
        }
        ret = request();
        if (ret >= 0) {
            ret = handle_response(turn, (size_t)ret, last);
        }
        if (ret <= 0) {
            return ret;
        }
        ret = last ? -ELOOP : 0;
    }
    return ret;
}

void agent_chat(const char *user_text)
{
    struct turn turn = { 0 };
    int ret;

    if (chat_config.model[0] == '\0') {
        agent_list_models();
        return;
    }

    history_begin_turn();
    ret = run_turn(&turn, user_text);
    if (ret == 0) {
        /* Models may claim to have done something without running a command */
        if (!turn.changed && !turn.refused) {
            printk("（這次沒有操作板子）\n");
        }
        return;
    }

    if (ret == LLM_E_CANCELLED) {
        printk("已取消。");
    }
    else if (ret == -ELOOP) {
        printk("已嘗試 %d 次仍未完成，先停下來。請換個說法或分成幾步。", MAX_ROUNDS);
    }
    else if (ret == -ENOMEM) {
        printk("這次對話太長，放不下了。");
    }
    if (turn.changed) {
        /* The LLM must still know about it later */
        printk("先前成功的動作仍然有效，可用 /status 查看。\n");
        history_add_note("assistant", "(Stopped here without an answer. Every command with ok was done.)");
    }
    else {
        printk("板子沒有變更。\n");
        history_cancel_turn();
    }
}

void agent_reset(void)
{
    history_reset();
}

void agent_list_models(void)
{
    int len = llm_request("/models", NULL, response, sizeof(response));
    struct mj data = mj_get(mj_parse(response, MAX(len, 0)), "data");
    char id[sizeof(chat_config.model)];
    int usable = 0;

    if (len < 0) {
        return;
    }
    for (int i = 0; mj_string(mj_get(mj_at(data, i), "id"), id, sizeof(id)) > 0; i++) {
        bool installed;

        /* FLM also lists models that are not downloaded */
        if (mj_bool(mj_get(mj_at(data, i), "installed"), &installed) && !installed) {
            continue;
        }
        usable++;
        printk("%s %s\n", strcmp(id, chat_config.model) == 0 ? "*" : " ", id);
    }
    if (usable == 0) {
        printk("伺服器沒有列出模型\n");
    }
    if (chat_config.model[0] == '\0') {
        printk("請用 /model <名稱> 選擇模型\n");
    }
}
