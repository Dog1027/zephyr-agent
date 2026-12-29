#include "agent.h"

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "chat_config.h"
#include "console.h"
#include "isa.h"
#include "shell.h"
#include "minijson.h"
#include "llm.h"
#include "tools.h"

#define HISTORY_SIZE  16384
#define RESPONSE_SIZE 40960 /* FLM lists all its models: 32 KB */
#define TEXT_SIZE     16384
#define MAX_TURNS     32
#define MAX_ROUNDS    10 /* LLM requests per message of the user */
#define MAX_BAD       2 /* empty or cut off answers in a row */
#define MAX_REPEATED  2 /* times a failed call is made again unchanged */
/* Part of the history that only the note at the end of a turn may use */
#define HISTORY_RESERVE 256

static const char system_prompt[] =
    "You control a small ESP32-C3 board for the user through a serial terminal. Answer in the "
    "user's language (Chinese: Traditional Chinese), short, plain text, no Markdown.\n"
    "\n"
    "For every request:\n"
    "1. Make sure you know what the user wants. If something necessary is missing and has no "
    "obvious value (for example the switch-off threshold), ask one short question and suggest a "
    "value. Otherwise do not ask.\n"
    "2. Use set_pin for one-time actions and add_rule for permanent behaviour if they do exactly "
    "what the user wants. add_rule only compares one input with fixed limits, or blinks. It cannot "
    "count, wait, or combine conditions (\"3 times in a row\", \"for 10 seconds\", \"and\").\n"
    "3. For everything else write an assembly function and use load_function. Never leave out a "
    "condition to make add_rule fit.\n"
    "Never ask for permission to use a tool and do not show code to the user: call the tool at once. "
    "The firmware shows what is needed and asks the user itself. If the user agrees to something "
    "you proposed, you still have to call the tool.\n"
    "If a tool returned an error, fix the cause and try again, or tell the user.\n"
    "Every message of the user starts with the state of the board in [brackets], added by the "
    "firmware. Use its values, but never repeat the block.\n"
    "\n";

/* The same with CONFIG_APP_LLM_SHELL */
static const char shell_system_prompt[] =
    "You control a small ESP32-C3 board for the user through its shell. Answer in the user's "
    "language (Chinese: Traditional Chinese), short, plain text, no Markdown.\n"
    "\n"
    "For every request:\n"
    "1. Make sure you know what the user wants. If something necessary is missing and has no "
    "obvious value (for example the switch-off threshold), ask one short question and suggest a "
    "value. Otherwise do not ask.\n"
    "2. Use pin for one-time actions and rule for permanent behaviour if they do exactly what the "
    "user wants. rule only has one limit for on and one for off, or blinks. It cannot count, wait, "
    "check a range, or combine conditions (\"3 times in a row\", \"for 10 seconds\", \"and\").\n"
    "3. For everything else write an assembly function and use func load. Run help asm before you "
    "write the first one. Never leave out a condition to make rule fit.\n"
    "Never ask for permission to run a command and do not show code to the user: run it at once. "
    "The firmware shows what is needed and asks the user itself. If the user agrees to something "
    "you proposed, you still have to run the command.\n"
    "If a command returned an error, fix the cause and try again, or tell the user.\n"
    "Every message of the user starts with the state of the board in [brackets], added by the "
    "firmware. Use its values, but never repeat the block.\n"
    "\n";

static const char shell_prompt[] =
    "\n"
    "To run commands, answer with nothing but lines starting with \"$ \". The output comes back in "
    "the next message. Without such a line nothing happens on the board, so never say something was "
    "done before you saw ok. After ok do not repeat the command; tell the user in one sentence. "
    "This is not Linux, there are only these commands:\n";

static const char shell_example[] =
    "\n"
    "Example of a conversation:\n"
    "User: Turn the light off\n"
    "You: $ pin led off\n"
    "User: $ pin led off\n"
    "ok: led is off\n"
    "You: The light is off.\n"
    "User: Turn it on when it was hot 5 times in a row\n"
    "You: $ help asm\n";

/* Tools are described and called as text instead of through the "tools" field of
 * the API: some servers silently drop that field for some models, which then
 * invent results.
 */
static const char tools_prompt[] =
    "\n"
    "Tools. To use one, answer with nothing but one line:\n"
    "CALL {\"name\":\"<tool>\",\"arguments\":{...}}\n"
    "The result comes back in the next message as RESULT. Without a CALL line nothing happens on "
    "the board, so never say something was done before you saw RESULT ok. After RESULT ok do not repeat "
    "the call; tell the user in one sentence. Definitions:\n";

/* At the very end: without an example, LLMs often claim to have done something instead of
 * calling the tool.
 */
static const char example_prompt[] =
    "\n\n"
    "Example of a conversation:\n"
    "User: Turn the light off\n"
    "You: CALL {\"name\":\"set_pin\",\"arguments\":{\"pin\":\"led\",\"on\":false}}\n"
    "User: RESULT set_pin: ok: led is off\n"
    "You: The light is off.\n";

/* Followed by isa_manual and isa_example */
static const char asm_prompt[] =
    "\n"
    "Assembly for load_function:\n"
    "The first line is .func name, the second line is .period ms, which is a multiple of 10. The "
    "function is called once per period and must run to ret.\n";

/* Messages after the system prompt as JSON, each with a leading comma. The
 * oldest turns are dropped when it is full.
 */
static struct {
    char data[HISTORY_SIZE];
    size_t len;
    size_t msg; /* where the message being added starts */
    size_t limit;
    size_t turns[MAX_TURNS]; /* where each message of the user starts */
    size_t num_turns;
} history;

static char response[RESPONSE_SIZE];
/* Decoded text of the current response */
static char text[TEXT_SIZE];

static void drop_oldest_turn(void)
{
    size_t n = history.turns[1];

    history.len -= n;
    history.msg -= n;
    memmove(history.data, history.data + n, history.len);
    history.num_turns--;
    for (size_t i = 0; i < history.num_turns; i++) {
        history.turns[i] = history.turns[i + 1] - n;
    }
}

static int history_write(void *arg, const char *data, size_t len)
{
    ARG_UNUSED(arg);

    while (history.len + len > history.limit) {
        if (history.num_turns <= 1) {
            return -ENOMEM;
        }
        drop_oldest_turn();
    }
    memcpy(history.data + history.len, data, len);
    history.len += len;
    return 0;
}

static void begin_turn(void)
{
    if (history.num_turns == MAX_TURNS) {
        drop_oldest_turn();
    }
    history.turns[history.num_turns++] = history.len;
}

static void cancel_turn(void)
{
    history.len = history.turns[--history.num_turns];
}

static void begin_message(struct mj_out *out, const char *role)
{
    history.msg = history.len;
    history.limit = sizeof(history.data) - HISTORY_RESERVE;
    mj_out_init(out, history_write, NULL);
    mj_raw(out, ",{\"role\":\"");
    mj_raw(out, role);
    mj_raw(out, "\",\"content\":\"");
}

/* On an error, nothing is left of the message */
static int end_message(struct mj_out *out)
{
    int ret;

    mj_raw(out, "\"}");
    ret = mj_out_finish(out);
    if (ret != 0) {
        history.len = history.msg;
    }
    return ret;
}

static int add_text_message(const char *role, const char *content)
{
    struct mj_out out;

    begin_message(&out, role);
    mj_text(&out, content);
    return end_message(&out);
}

/* With the state of the board: saves a request, and models that do not think of
 * calling get_status still know the real values.
 */
static int add_user_message(const char *content)
{
    static char status[1024];
    struct mj_out out;

    tools_status(status, sizeof(status));
    begin_message(&out, "user");
    mj_text(&out, "[");
    mj_text_n(&out, status, strlen(status) - 1); /* without the last line break */
    mj_text(&out, "]\n\n");
    mj_text(&out, content);
    return end_message(&out);
}

static int add_tool_result(const char *name, const char *result)
{
    struct mj_out out;

    begin_message(&out, "user");
    mj_text(&out, "RESULT ");
    mj_text(&out, name);
    mj_text(&out, ": ");
    mj_text(&out, result);
    return end_message(&out);
}

/* Ends a turn without an answer of the LLM. If the board was changed, the LLM
 * must still know about it later; otherwise the turn is forgotten.
 */
static void abandon_turn(bool changed)
{
    struct mj_out out;

    if (!changed) {
        cancel_turn();
        return;
    }
    begin_message(&out, "assistant");
    history.limit = sizeof(history.data);
    mj_text(&out, "(Stopped here without an answer. Everything with RESULT ok was done.)");
    end_message(&out);
}

static void write_body(struct mj_out *out)
{
    mj_raw(out, "{\"model\":");
    mj_quoted(out, chat_config.model);
    mj_raw(out, ",\"stream\":false,\"temperature\":0.2,\"max_tokens\":4096,\"messages\":["
                  "{\"role\":\"system\",\"content\":\"");
    if (IS_ENABLED(CONFIG_APP_LLM_SHELL)) {
        mj_text(out, shell_system_prompt);
        tools_describe_hardware(out);
        mj_text(out, shell_prompt);
        shell_describe(out);
        mj_text(out, shell_example);
        mj_raw(out, "\"}");
        mj_raw_n(out, history.data, history.len);
        mj_raw(out, "]}");
        return;
    }
    mj_text(out, system_prompt);
    tools_describe_hardware(out);
    mj_text(out, asm_prompt);
    mj_text(out, isa_manual);
    mj_text(out, isa_example);
    mj_text(out, tools_prompt);
    mj_text(out, tools_json);
    mj_text(out, example_prompt);
    mj_raw(out, "\"}");
    mj_raw_n(out, history.data, history.len);
    mj_raw(out, "]}");
}

/* --- /debug --- */

static enum agent_debug debug;

void agent_set_debug(enum agent_debug mode)
{
    debug = mode;
}

static int print_raw(void *arg, const char *data, size_t len)
{
    ARG_UNUSED(arg);
    printk("%.*s", (int)len, data);
    return 0;
}

/* Prints a decoded string; uses the text buffer */
static void print_text(const char *title, struct mj value)
{
    int len = mj_string(value, text, sizeof(text));

    if (len > 0) {
        printk("--- %s ---\n%s\n", title, text);
    }
    else if (len < 0 && mj_is_string(value)) {
        printk("--- %s ---\n（太長，請用 /debug raw）\n", title);
    }
}

static void debug_request(void)
{
    size_t pos = 0;
    size_t new_from = 0;

    if (debug == AGENT_DEBUG_RAW) {
        struct mj_out out;

        printk("\n--- 送出 ---\n");
        mj_out_init(&out, print_raw, NULL);
        write_body(&out);
        mj_out_finish(&out);
        printk("\n");
        return;
    }

    /* Everything after the last answer has not been sent before. Two passes:
     * find it, then print it. Each message has a leading comma.
     */
    for (int pass = 0; pass < 2; pass++) {
        for (pos = new_from; pos < history.len;) {
            struct mj m = mj_parse(history.data + pos + 1, history.len - pos - 1);
            char role[12];

            if (m.s == NULL) {
                break;
            }
            pos = (size_t)(m.s + m.len - history.data);
            mj_string(mj_get(m, "role"), role, sizeof(role));
            if (pass == 1) {
                print_text("送出", mj_get(m, "content"));
            }
            else if (strcmp(role, "assistant") == 0) {
                new_from = pos;
            }
        }
    }
}

static void debug_response(int len, int64_t ms)
{
    struct mj root = mj_parse(response, len);
    struct mj choice = mj_at(mj_get(root, "choices"), 0);
    struct mj message = mj_get(choice, "message");
    struct mj usage = mj_get(root, "usage");
    int32_t in = 0, out = 0;
    char reason[16];

    if (debug == AGENT_DEBUG_RAW) {
        printk("--- 收到 ---\n");
        print_raw(NULL, response, len);
        printk("\n");
    }
    else {
        print_text("思考", mj_get(message, "reasoning_content"));
        print_text("回答", mj_get(message, "content"));
    }
    mj_int(mj_get(usage, "prompt_tokens"), &in);
    mj_int(mj_get(usage, "completion_tokens"), &out);
    mj_string(mj_get(choice, "finish_reason"), reason, sizeof(reason));
    printk("--- %d.%d 秒，輸入 %d、輸出 %d tokens，結束原因 %s ---\n", (int)(ms / 1000),
        (int)(ms % 1000 / 100), (int)in, (int)out, reason[0] != '\0' ? reason : "?");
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

/* Start of the next line beginning with word, or NULL */
static char *find_line(char *s, const char *word)
{
    while (s != NULL) {
        s += strspn(s, " \t\n");
        if (strncmp(s, word, strlen(word)) == 0) {
            return s;
        }
        s = strchr(s, '\n');
    }
    return NULL;
}

struct turn {
    bool changed; /* a tool changed the board */
    bool refused; /* the user refused a tool */
    int bad; /* empty or cut off answers in a row */
    /* Calls that failed since the board was last changed */
    uint32_t failed[8];
    size_t num_failed;
    int repeated; /* how often one of them was made again */
};

/* FNV-1a */
static uint32_t hash(uint32_t h, const char *s, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        h = (h ^ (uint8_t)s[i]) * 16777619U;
    }
    return h;
}

/* Identifies a call. For functions only the source counts: the description
 * changes nothing.
 */
static uint32_t call_id(const char *name, struct mj args)
{
    struct mj source = mj_get(args, "source");

    args = source.s != NULL ? source : args;
    return hash(hash(2166136261U, name, strlen(name)), args.s, args.len);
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

/* Runs a tool, or load_program if source is not NULL, and adds the result to the history */
static int run_tool(struct turn *turn, const char *name, struct mj args, const char *source,
    size_t len)
{
    static char result[1024];
    enum tools_status status = TOOLS_NO_CHANGE;
    uint32_t id = source != NULL ? hash(2166136261U, source, len) : call_id(name, args);

    if (failed_before(turn, id)) {
        turn->repeated++;
        strcpy(result, "error: this is exactly the same as a call that failed before, so it was not "
                       "tried again. Read that error and change the part it names");
    }
    else {
        status = source != NULL ? tools_load_program(source, len, result, sizeof(result))
                                : tools_call(name, args, result, sizeof(result));
        if (status == TOOLS_DONE) {
            turn->num_failed = 0; /* the same call may work now */
        }
        else if (strncmp(result, "error", 5) == 0) {
            turn->failed[turn->num_failed++ % ARRAY_SIZE(turn->failed)] = id;
        }
    }
    turn->changed |= status == TOOLS_DONE;
    turn->refused |= status == TOOLS_REFUSED;
    printk("  [%s] %s%s", name, result,
        result[0] != '\0' && result[strlen(result) - 1] == '\n' ? "" : "\n");
    return add_tool_result(name, result);
}

static int run_call(struct turn *turn, struct mj call)
{
    static const char invalid[] =
        "error: expected CALL {\"name\":\"...\",\"arguments\":{...}} with valid JSON";
    char name[32];

    if (call.s == NULL || mj_string(mj_get(call, "name"), name, sizeof(name)) < 0) {
        printk("  [CALL] %s\n", invalid);
        return add_tool_result("CALL", invalid);
    }
    return run_tool(turn, name, mj_get(call, "arguments"), NULL, 0);
}

static bool knows_manual(void)
{
    static const char title[] = SHELL_MANUAL_TITLE;

    for (size_t i = 0; i + sizeof(title) - 1 <= history.len; i++) {
        if (memcmp(history.data + i, title, sizeof(title) - 1) == 0) {
            return true;
        }
    }
    return false;
}

/* Like run_tool() for a shell command, or for a program without one */
static int run_command(struct turn *turn, const char *cmd, size_t len)
{
    const char *result;
    enum tools_status status = TOOLS_NO_CHANGE;
    uint32_t id = hash(2166136261U, cmd, len);
    const char *line = *cmd == '.' ? "$ func load" : cmd;
    int line_len = (int)(*cmd == '.' ? strlen(line) : MIN(len, strcspn(cmd, "\r\n")));
    struct mj_out out;

    printk("  %.*s\n", line_len, line);
    if (failed_before(turn, id)) {
        turn->repeated++;
        result = "error: this is exactly the same as a command that failed before, so it was not "
                 "tried again. Read that error and change the part it names";
    }
    else {
        result = shell_run(cmd, len, knows_manual(), &status);
        if (status == TOOLS_DONE) {
            turn->num_failed = 0; /* the same command may work now */
        }
        else if (strncmp(result, "error", 5) == 0) {
            turn->failed[turn->num_failed++ % ARRAY_SIZE(turn->failed)] = id;
        }
    }
    turn->changed |= status == TOOLS_DONE;
    turn->refused |= status == TOOLS_REFUSED;
    printk("  [shell] %s\n", strstr(result, SHELL_MANUAL_TITLE) != NULL ? "（組語手冊）" : result);

    begin_message(&out, "user");
    mj_text_n(&out, line, (size_t)line_len);
    mj_text(&out, "\n");
    mj_text(&out, result);
    return end_message(&out);
}

static int run_commands(struct turn *turn, char *content, bool last)
{
    const char *cmd;
    size_t len = 0;
    const char *end = content;
    bool knew_manual;
    int ret;

    cmd = shell_find(content, &len);
    printk("%.*s", (int)(cmd - content), content);
    if (last) {
        return -ELOOP;
    }
    /* Without what follows the last command: often output that the LLM made up */
    for (; cmd != NULL; cmd = shell_find(end, &len)) {
        end = cmd + len;
    }
    content[end - content] = '\0';
    ret = add_text_message("assistant", content);
    knew_manual = knows_manual();
    for (cmd = shell_find(content, &len);
        ret == 0 && cmd != NULL && !turn->refused && turn->repeated < MAX_REPEATED;
        cmd = shell_find(cmd + len, &len)) {
        ret = run_command(turn, cmd, len);
        if (!knew_manual && knows_manual()) {
            break; /* the rest was written without the manual */
        }
    }
    return ret;
}

/* A complete program in an answer without CALL: LLMs like to show it and ask whether to
 * load it. From .func to the end of the code block or of the answer.
 */
static const char *find_program(char *content, size_t *len)
{
    char *start = find_line(content, ".func");
    const char *end;

    if (start == NULL || find_line(start, ".period") == NULL) {
        return NULL;
    }
    end = strstr(start, "```");
    *len = end != NULL ? (size_t)(end - start) : strlen(start);
    return start;
}

/* Nothing of an incomplete answer may be executed. Returns 1 to ask again. */
static int handle_bad_answer(struct turn *turn, bool cut_off)
{
    int ret;

    turn->bad++;
    printk(cut_off ? "（LLM 的回答太長被截斷，沒有執行其中的動作）\n" : "（LLM 沒有回答）\n");
    if (turn->bad == MAX_BAD) {
        printk("請換個說法再試一次。\n");
        return -ENODATA;
    }
    ret = add_text_message("user", cut_off
            ? "Your answer was cut off at the length limit and nothing of it was executed. Think "
              "less and answer shorter."
            : IS_ENABLED(CONFIG_APP_LLM_SHELL)
            ? "Your answer was empty. Answer the user or run a command."
            : "Your answer was empty. Answer the user or CALL a tool.");
    return ret != 0 ? ret : 1;
}

/* Decides whether the LLM gets the results. Returns like handle_response(). */
static int after_tools(struct turn *turn, int ret)
{
    if (ret == 0 && turn->refused) {
        static const char question[] = "已取消。想怎麼改？";

        /* No further request: the LLM would only ask for the same again */
        printk("%s\n", question);
        return add_text_message("assistant", question);
    }
    if (ret == 0 && turn->repeated >= MAX_REPEATED) {
        static const char stuck[] = "同樣的錯誤一直重複，我先停下來。可以換個說法，或告訴我要改哪裡。";

        /* Kept in the history, so that the user can give a hint */
        printk("%s\n", stuck);
        return add_text_message("assistant", stuck);
    }
    return ret != 0 ? ret : 1;
}

/* Returns 1 to continue with another request, 0 if the turn is finished, or an
 * error. In the last round tools are not allowed any more.
 */
static int handle_response(struct turn *turn, int len, bool last)
{
    struct mj choice = mj_at(mj_get(mj_parse(response, len), "choices"), 0);
    struct mj message = mj_get(choice, "message");
    char *content, *call, *invented;
    const char *program;
    size_t program_len;
    char reason[16];
    int ret;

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

    if (IS_ENABLED(CONFIG_APP_LLM_SHELL) && shell_find(content, &program_len) != NULL) {
        ret = run_commands(turn, content, last);
        return ret == -ELOOP ? ret : after_tools(turn, ret);
    }
    call = IS_ENABLED(CONFIG_APP_LLM_SHELL) ? NULL : find_line(content, "CALL");
    if (call == NULL) {
        printk("%s\n", content);
        ret = add_text_message("assistant", content);
        program = last ? NULL : find_program(content, &program_len);
        if (ret != 0 || program == NULL) {
            return ret;
        }
        /* It is checked and the user is asked, as always */
        ret = IS_ENABLED(CONFIG_APP_LLM_SHELL)
            ? run_command(turn, program, program_len)
            : run_tool(turn, "load_function", (struct mj){ 0 }, program, program_len);
        return after_tools(turn, ret);
    }

    /* Results the LLM made up itself, and everything it concluded from them */
    invented = find_line(call, "RESULT");
    if (invented != NULL) {
        *invented = '\0';
    }
    if (call > content) {
        printk("%.*s", (int)(call - content), content);
    }
    if (last) {
        return -ELOOP;
    }

    ret = add_text_message("assistant", content);
    while (ret == 0 && call != NULL && !turn->refused && turn->repeated < MAX_REPEATED) {
        char *json = call + strlen("CALL");
        struct mj value;

        json += strspn(json, ": \t");
        value = mj_parse(json, json[0] == '{' ? strlen(json) : 0);
        ret = run_call(turn, value);
        /* Skip the arguments: they may contain anything */
        call = find_line(value.s != NULL ? (char *)value.s + value.len : strchr(json, '\n'), "CALL");
    }
    return after_tools(turn, ret);
}

/* Trying again is safe: tools only run after a complete response */
static int request(void)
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

void agent_chat(const char *user_text)
{
    struct turn turn = { 0 };
    int64_t start;
    int ret;

    if (chat_config.model[0] == '\0') {
        agent_list_models();
        if (chat_config.model[0] == '\0') {
            return;
        }
    }

    begin_turn();
    ret = add_user_message(user_text);
    ret = ret != 0 ? ret : 1;
    for (int round = 1; ret > 0; round++) {
        bool last = round == MAX_ROUNDS;

        if (last) {
            ret = add_text_message("user",
                "This is the last step: no more tools or commands. Tell the user what was done "
                "and what was not.");
            if (ret != 0) {
                break;
            }
        }
        if (debug != AGENT_DEBUG_OFF) {
            debug_request();
        }
        printk("...\r");
        start = k_uptime_get();
        ret = request();
        if (ret < 0) {
            break;
        }
        if (debug != AGENT_DEBUG_OFF) {
            debug_response(ret, k_uptime_get() - start);
        }
        ret = handle_response(&turn, ret, last);
        if (last && ret > 0) {
            ret = -ELOOP;
        }
    }

    if (ret == 0) {
        /* Models may claim to have done something without calling a tool */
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
    printk(turn.changed ? "先前成功的動作仍然有效，可用 /status 查看。\n" : "板子沒有變更。\n");
    abandon_turn(turn.changed);
}

void agent_reset(void)
{
    history.len = 0;
    history.num_turns = 0;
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
