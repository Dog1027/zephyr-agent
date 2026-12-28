#include "agent.h"

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "chat_config.h"
#include "minijson.h"
#include "llm.h"
#include "tools.h"

#define HISTORY_SIZE  16384
#define RESPONSE_SIZE 16384
#define MAX_TURNS     32
#define MAX_ROUNDS    10 /* LLM requests per message of the user */

static const char system_prompt[] =
    "You control a small ESP32-C3 board for the user through a serial terminal. Answer in the "
    "user's language (Chinese: Traditional Chinese), short, plain text, no Markdown.\n"
    "\n"
    "For every request:\n"
    "1. Make sure you know what the user wants. If something necessary is missing and has no "
    "obvious value (for example the switch-off threshold), ask one short question and suggest a "
    "value. Otherwise do not ask.\n"
    "2. Use set_pin for one-time actions and add_rule for permanent behaviour if they fit.\n"
    "3. Only if they cannot do it, write an assembly function and use load_function.\n"
    "Only claim something was done after a tool returned ok. If it returned an error, fix the "
    "cause and try again, or tell the user. Call get_status for current values.\n"
    "\n";

static const char asm_prompt[] =
    "\n"
    "Assembly for load_function (RISC-V subset, one instruction per line, # for comments):\n"
    ".func name / .period ms come first; period is a multiple of 10. The function is called once "
    "per period and must run to ret.\n"
    "Registers: a1-a7, t0-t5, zero (read only). Every register must be written before it is "
    "read; values are lost between calls.\n"
    "Memory only by name: lw t0, ctx.temp / lw t0, ctx.time_ms / lw or sw t0, ctx.s0 to ctx.s7 "
    "(kept between calls, 0 at first) / sw t0, GPIO_OUT_W1TS or GPIO_OUT_W1TC / lw t0, GPIO_IN.\n"
    "add sub and or xor sll srl sra slt sltu mul div divu rem remu rd, rs1, rs2\n"
    "addi andi ori xori slti sltiu rd, rs1, imm (-2048 to 2047) / slli srli srai rd, rs1, 0-31\n"
    "beq bne blt bge bltu bgeu rs1, rs2, label / j label / li rd, number / mv rd, rs / ret / "
    "fail N (1-255, reports an error; 3 in a row stop the function)\n"
    "Jumps only go forward: no loops, no calls, no other instructions. The last instruction must "
    "be ret, fail or j. At most 128 instructions.\n"
    "A value written to GPIO_OUT_* must be set with li in the same block, after the last label.\n"
    "Example, LED on after temp was above 50 for 5 calls in a row:\n"
    ".func hot5\n"
    ".period 1000\n"
    "lw t0, ctx.temp\n"
    "li t1, 50\n"
    "blt t1, t0, hot\n"
    "sw zero, ctx.s0\n"
    "li t2, 0x100\n"
    "sw t2, GPIO_OUT_W1TS\n"
    "ret\n"
    "hot:\n"
    "lw t3, ctx.s0\n"
    "addi t3, t3, 1\n"
    "sw t3, ctx.s0\n"
    "li t4, 5\n"
    "blt t3, t4, wait\n"
    "li t2, 0x100\n"
    "sw t2, GPIO_OUT_W1TC\n"
    "wait:\n"
    "ret\n";

/* Messages after the system prompt as JSON, each with a leading comma. The
 * oldest turns are dropped when it is full.
 */
static struct {
    char data[HISTORY_SIZE];
    size_t len;
    size_t turns[MAX_TURNS]; /* where each message of the user starts */
    size_t num_turns;
} history;

static char response[RESPONSE_SIZE];
/* Decoded text or arguments of the current response */
static char text[RESPONSE_SIZE];

static void drop_oldest_turn(void)
{
    size_t n = history.turns[1];

    history.len -= n;
    memmove(history.data, history.data + n, history.len);
    history.num_turns--;
    for (size_t i = 0; i < history.num_turns; i++) {
        history.turns[i] = history.turns[i + 1] - n;
    }
}

static int history_write(void *arg, const char *data, size_t len)
{
    ARG_UNUSED(arg);

    while (history.len + len > sizeof(history.data)) {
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

static int add_text_message(const char *role, const char *content)
{
    struct mj_out out;

    mj_out_init(&out, history_write, NULL);
    mj_raw(&out, ",{\"role\":\"");
    mj_raw(&out, role);
    mj_raw(&out, "\",\"content\":");
    mj_quoted(&out, content);
    mj_raw(&out, "}");
    return mj_out_finish(&out);
}

static int add_tool_calls(const char *content, struct mj calls)
{
    struct mj_out out;

    mj_out_init(&out, history_write, NULL);
    mj_raw(&out, ",{\"role\":\"assistant\",\"content\":");
    mj_quoted(&out, content);
    mj_raw(&out, ",\"tool_calls\":");
    mj_raw_n(&out, calls.s, calls.len);
    mj_raw(&out, "}");
    return mj_out_finish(&out);
}

static int add_tool_result(struct mj id, const char *result)
{
    struct mj_out out;

    mj_out_init(&out, history_write, NULL);
    mj_raw(&out, ",{\"role\":\"tool\",\"tool_call_id\":");
    if (mj_is_string(id)) {
        mj_raw_n(&out, id.s, id.len);
    }
    else {
        mj_raw(&out, "\"\"");
    }
    mj_raw(&out, ",\"content\":");
    mj_quoted(&out, result);
    mj_raw(&out, "}");
    return mj_out_finish(&out);
}

static void write_body(struct mj_out *out)
{
    mj_raw(out, "{\"model\":");
    mj_quoted(out, chat_config.model);
    mj_raw(out, ",\"stream\":false,\"temperature\":0.2,\"max_tokens\":4096,\"messages\":["
                  "{\"role\":\"system\",\"content\":\"");
    mj_text(out, system_prompt);
    tools_describe_hardware(out);
    mj_text(out, asm_prompt);
    mj_raw(out, "\"}");
    mj_raw_n(out, history.data, history.len);
    mj_raw(out, "],\"tools\":");
    mj_raw(out, tools_json);
    mj_raw(out, "}");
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

/* Returns the number of tool calls, 0 if this was the final answer, or an error */
static int handle_response(int len)
{
    struct mj choice = mj_at(mj_get(mj_parse(response, len), "choices"), 0);
    struct mj message = mj_get(choice, "message");
    struct mj calls = mj_get(message, "tool_calls");
    static char result[1024];
    char name[32];
    char *content = text;
    int n = 0;
    int ret;

    if (message.s == NULL) {
        printk("看不懂 LLM 的回應：%.200s\n", response);
        return -EBADMSG;
    }

    mj_string(mj_get(message, "content"), text, sizeof(text));
    content = without_thinking(content);
    if (content[0] != '\0') {
        printk("%s\n", content);
    }

    if (mj_at(calls, 0).s == NULL) {
        if (content[0] == '\0') {
            printk("（LLM 沒有回答，請換個說法再試一次）\n");
            return -ENODATA;
        }
        return add_text_message("assistant", content);
    }

    ret = add_tool_calls(content, calls);
    for (struct mj call; ret == 0 && (call = mj_at(calls, n)).s != NULL; n++) {
        struct mj function = mj_get(call, "function");
        struct mj args = mj_get(function, "arguments");

        /* Normally a string containing JSON, but some servers send an object */
        if (mj_is_string(args)) {
            int args_len = mj_string(args, text, sizeof(text));

            args = mj_parse(text, MAX(args_len, 0));
        }
        mj_string(mj_get(function, "name"), name, sizeof(name));
        tools_call(name, args, result, sizeof(result));
        printk("  [%s] %s%s", name, result,
            result[0] != '\0' && result[strlen(result) - 1] == '\n' ? "" : "\n");
        ret = add_tool_result(mj_get(call, "id"), result);
    }
    return ret != 0 ? ret : n;
}

void agent_chat(const char *user_text)
{
    int ret;

    if (chat_config.model[0] == '\0') {
        agent_list_models();
        if (chat_config.model[0] == '\0') {
            return;
        }
    }

    begin_turn();
    ret = add_text_message("user", user_text);
    for (int round = 0; ret == 0; round++) {
        if (round == MAX_ROUNDS) {
            printk("已嘗試 %d 次仍未完成，先停下來。請換個說法或分成幾步。\n", MAX_ROUNDS);
            ret = -ELOOP;
            break;
        }
        printk("...\r");
        ret = llm_request("/chat/completions", write_body, response, sizeof(response));
        if (ret < 0) {
            break;
        }
        ret = handle_response(ret);
        if (ret == 0) {
            return;
        }
        if (ret > 0) {
            ret = 0;
        }
    }

    if (ret == -ENOMEM) {
        printk("這次對話太長，放不下了。\n");
    }
    /* Never leave half a turn: tool calls without results are invalid */
    cancel_turn();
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
    int i;

    if (len < 0) {
        return;
    }
    for (i = 0; mj_string(mj_get(mj_at(data, i), "id"), id, sizeof(id)) > 0; i++) {
        if (i == 0 && chat_config.model[0] == '\0' && mj_at(data, 1).s == NULL) {
            strcpy(chat_config.model, id);
            chat_config_save();
        }
        printk("%s %s\n", strcmp(id, chat_config.model) == 0 ? "*" : " ", id);
    }
    if (i == 0) {
        printk("伺服器沒有列出模型\n");
    }
    if (chat_config.model[0] == '\0') {
        printk("請用 /model <名稱> 選擇模型\n");
    }
}
