#include "agent.h"

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "chat_config.h"
#include "console.h"
#include "events.h"
#include "history.h"
#include "llm.h"
#include "llm_debug.h"
#include "llm_tool.h"
#include "memory_list.h"
#include "minijson.h"
#include "prompt.h"
#include "shell.h"

#define RESPONSE_SIZE 40960 /* FLM lists all its models: 32 KB */
#define TEXT_SIZE     16384
#define MAX_TOKENS    2048 /* per answer; the longest function needs about 1500 */
#define MAX_ROUNDS    20 /* LLM requests per message of the user */
#define MAX_BAD       2 /* answers without effect in a row: empty, cut off, ... */
#define MAX_REPEATED  2 /* times a failed command is run again unchanged */

static char response[RESPONSE_SIZE];
/* Decoded text or command of the current response */
static char text[TEXT_SIZE];

struct turn {
    bool changed; /* a command changed the board */
    bool refused; /* the user refused a command */
    bool manual; /* the last command only returned the manual */
    bool failed_last; /* the last command failed */
    bool told_to_call; /* that a command in the text is not executed */
    bool reminded; /* that something is not done, and no command since then */
    int bad; /* answers without effect in a row */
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
    mj_raw(out, ",\"stream\":false,\"temperature\":0.2,\"max_tokens\":" STRINGIFY(MAX_TOKENS) ",\"tools\":");
    llm_tool_describe(out);
    mj_raw(out, ",\"messages\":[{\"role\":\"system\",\"content\":\"");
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
        printk("Trying again in %d s (%d/%d), Ctrl-C to cancel\n", wait_s[i], (int)i + 1,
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

    events_print();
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
    static const char status[] = "status";
    struct shell_result result = shell_run(status, strlen(status), false);
    struct mj_out *out = history_begin("user");

    mj_text(out, "[");
    mj_text(out, result.output);
    events_describe(out);
    /* Only the names, or the LLM overlooks them if the user speaks another language */
    for (size_t i = 0, n = 0; i < MEMORY_MAX; i++) {
        const struct memory *m = memory_list_get(i);

        if (m != NULL) {
            mj_text(out, n++ == 0 ? "\nremembered, see above: " : ", ");
            mj_text(out, m->name);
        }
    }
    mj_text(out, "]\n\n");
    mj_text(out, content);
    return history_end();
}

/* --- Commands --- */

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

static struct shell_result run_command(struct turn *turn, const char *cmd, size_t len, bool knows_manual)
{
    static const char repeated[] =
        "error: this is exactly the same as a command that failed before, so it was not tried again. "
        "Read that error and change the part it names";
    struct shell_result result = { .output = repeated, .failed = true };
    uint32_t id = hash(2166136261U, cmd, len);

    printk("  $ %.*s\n", (int)MIN(len, strcspn(cmd, "\r\n")), cmd);
    if (failed_before(turn, id)) {
        turn->repeated++;
    }
    else {
        result = shell_run(cmd, len, knows_manual);
        if (result.changed) {
            turn->num_failed = 0; /* the same command may work now */
        }
        else if (result.failed && !result.temporary) {
            turn->failed[turn->num_failed++ % ARRAY_SIZE(turn->failed)] = id;
        }
    }
    turn->changed |= result.changed;
    turn->refused |= result.refused;
    return result;
}

/* Runs the commands of one call, up to the first error, and writes their output. Returns false
 * if the other calls must not be run.
 */
static bool run_call(struct turn *turn, struct mj call, struct mj_out *out)
{
    bool knows_manual = history_contains(SHELL_MANUAL_TITLE);
    size_t len = 0;
    const char *cmd = llm_tool_command(call, text, sizeof(text)) > 0 ? shell_find(text, &len) : NULL;

    if (cmd == NULL) {
        printk("  (empty command)\n");
        mj_text(out, "error: the argument command is missing");
        return true;
    }
    while (cmd != NULL) {
        struct shell_result result = run_command(turn, cmd, len, knows_manual);
        bool manual = strstr(result.output, SHELL_MANUAL_TITLE) != NULL;

        turn->manual = manual;
        turn->reminded = false;
        turn->failed_last = result.failed;
        printk("  %s\n", manual ? "(assembly manual)" : result.output);
        mj_text(out, result.output);
        cmd = shell_find(cmd + len, &len);
        if (turn->refused || turn->repeated >= MAX_REPEATED || (manual && !knows_manual)) {
            return false; /* the rest was written without the manual */
        }
        if (cmd != NULL) {
            mj_text(out, result.failed ? "\n(The lines after it were not run.)" : "\n");
        }
        if (result.failed) {
            break;
        }
    }
    return true;
}

/* Every call gets a result, as the API demands */
static int run_calls(struct turn *turn, struct mj calls)
{
    bool go_on = true;
    int ret = 0;

    for (size_t i = 0; ret == 0 && mj_at(calls, i).s != NULL; i++) {
        struct mj call = mj_at(calls, i);
        struct mj_out *out = history_begin_result(mj_get(call, "id"));

        if (go_on) {
            go_on = run_call(turn, call, out);
        }
        else {
            mj_text(out, "Not run, because of the result before.");
        }
        ret = history_end();
    }
    return ret;
}

/* --- Answers ---
 *
 * These return 1 to continue with another request, 0 if the turn is finished, or an error.
 */

/* Tells the LLM why its answer had no effect; nothing of it was executed */
static int reject_answer(struct turn *turn, const char *for_user, const char *for_llm)
{
    int ret;

    turn->bad++;
    printk("(%s)\n", for_user);
    if (turn->bad == MAX_BAD) {
        printk("Please try again in other words.\n");
        return -ENODATA;
    }
    ret = history_add("user", for_llm);
    return ret != 0 ? ret : 1;
}

/* Decides whether the LLM gets the output of its commands */
static int after_commands(const struct turn *turn)
{
    const char *answer;

    if (turn->refused) {
        /* No further request: the LLM would only ask for the same again */
        answer = "Cancelled. What should be different?";
    }
    else if (turn->repeated >= MAX_REPEATED) {
        /* Kept in the history, so that the user can give a hint */
        answer = "The same error keeps coming back, so I stop here. Say it in other words, or tell me what to change.";
    }
    else {
        return 1;
    }
    printk("%s\n", answer);
    return history_add("assistant", answer);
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

/* For mj_out: into another string, so that everything is escaped twice */
static int write_escaped(void *arg, const char *data, size_t len)
{
    mj_text_n(arg, data, len);
    return 0;
}

static int write_response(void *arg, const char *data, size_t len)
{
    size_t *used = arg;

    if (len >= sizeof(response) - *used) {
        return -ENOMEM;
    }
    memcpy(response + *used, data, len);
    *used += len;
    return 0;
}

/* Runs a command that is in text, as if the LLM had called the tool. Overwrites response. */
static int run_as_call(struct turn *turn, const char *command)
{
    struct mj_out out, arguments;
    struct mj calls;
    size_t len = 0;
    int ret;

    mj_out_init(&out, write_response, &len);
    mj_out_init(&arguments, write_escaped, &out);
    mj_raw(&out, "[{\"id\":\"text\",\"type\":\"function\",\"function\":{\"name\":\"shell\",\"arguments\":\"");
    mj_raw(&arguments, "{\"command\":\"");
    mj_text(&arguments, command);
    mj_raw(&arguments, "\"}");
    ret = mj_out_finish(&arguments);
    mj_raw(&out, "\"}}]");
    ret = ret != 0 ? ret : mj_out_finish(&out);
    if (ret != 0) {
        return ret;
    }
    calls = mj_parse(response, len);
    ret = history_add_calls("", calls);
    ret = ret != 0 ? ret : run_calls(turn, calls);
    return ret != 0 ? ret : after_commands(turn);
}

static int handle_response(struct turn *turn, size_t len, bool last)
{
    struct mj choice = mj_at(mj_get(mj_parse(response, len), "choices"), 0);
    struct mj message = mj_get(choice, "message");
    struct mj calls = mj_get(message, "tool_calls");
    bool has_calls = mj_at(calls, 0).s != NULL;
    char *content;
    char reason[16];
    int ret;

    if (message.s == NULL) {
        printk("Cannot understand the answer of the LLM: %.200s\n", response);
        return -EBADMSG;
    }

    /* Not every server gives a reason, but if it does, it must be a normal end */
    mj_string(mj_get(choice, "finish_reason"), reason, sizeof(reason));
    if (reason[0] != '\0' && strcmp(reason, "stop") != 0
        && strcmp(reason, "tool_calls") != 0) {
        return reject_answer(turn, "The answer was cut off because it was too long, nothing in it was run",
            "Your answer was cut off at the length limit and nothing of it was executed. Think "
            "less and answer shorter, with short comments in functions.");
    }
    mj_string(mj_get(message, "content"), text, sizeof(text));
    content = without_thinking(text);
    if (content[0] == '\0' && !has_calls) {
        return reject_answer(turn, "The LLM gave no answer",
            "Your answer was empty. Answer the user or run a command.");
    }
    if (content[0] != '\0') {
        printk("%s\n", content);
    }
    if (!has_calls) {
        if (!last && turn->told_to_call && shell_is_command(content)) {
            /* It was told that this is only text and answers with a command again: it wants to run it */
            turn->bad = 0;
            return run_as_call(turn, content);
        }
        ret = history_add("assistant", content);
        if (ret == 0 && !last && shell_is_command(content)) {
            turn->told_to_call = true;
            return reject_answer(turn, "The LLM only wrote the command and did not run it",
                "This was only text, nothing was executed. Call the tool shell with this command.");
        }
        /* Models announce the next step and stop, or say that it is done. Not twice in a row:
         * it may also have been a question, or cannot be done.
         */
        if (ret == 0 && !last && !turn->reminded && (turn->manual || turn->failed_last)) {
            turn->reminded = true;
            return turn->manual
                ? reject_answer(turn, "The LLM read the manual, but loaded no function",
                    "No function was loaded: you only read the manual. Call the tool shell now with "
                    "function load <<EOF and the complete function, or tell the user that it is not done.")
                : reject_answer(turn, "The last command failed and the LLM did not try again",
                    "Your last command failed, so it is not done. Call the tool shell now with the "
                    "corrected command, or tell the user what is not done and why.");
        }
        return ret;
    }
    turn->bad = 0;
    if (last) {
        return -ELOOP;
    }
    ret = history_add_calls(content, calls);
    ret = ret != 0 ? ret : run_calls(turn, calls);
    return ret != 0 ? ret : after_commands(turn);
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
            printk("(This did not change the board)\n");
        }
        return;
    }

    if (ret == LLM_E_CANCELLED) {
        printk("Cancelled. ");
    }
    else if (ret == -ELOOP) {
        printk("Stopped: not finished after %d tries. Say it in other words or in smaller steps. ", MAX_ROUNDS);
    }
    else if (ret == -ENOMEM) {
        printk("This conversation does not fit into the memory. ");
    }
    if (turn.changed) {
        /* The LLM must still know about it later */
        printk("What was done before still applies, see /status.\n");
        if (ret == -ENOMEM) {
            /* Without the calls that have no result */
            history_cancel_turn();
            history_begin_turn();
            history_add_note("user", "(My last request did not fit into the memory and was stopped. Some "
                                     "of its commands were done.)");
        }
        history_add_note("assistant", "(Stopped here without an answer. Every command with ok was done.)");
    }
    else {
        printk("The board was not changed.\n");
        history_cancel_turn();
    }
}

void agent_run_command(const char *command)
{
    struct shell_result result = shell_run(command, strlen(command), true);
    struct mj_out *out;

    printk("%s\n", result.output);

    history_begin_turn();
    out = history_begin("user");
    mj_text(out, "(I ran this command myself)\n$ ");
    mj_text(out, command);
    mj_text(out, "\n");
    mj_text(out, result.output);
    if (history_end() != 0) {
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
        printk("The server lists no models\n");
    }
    if (chat_config.model[0] == '\0') {
        printk("Choose one with /model <name>\n");
    }
}
