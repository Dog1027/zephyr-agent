#include "menu.h"

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "agent.h"
#include "chat_config.h"
#include "chat_wifi.h"
#include "console.h"
#include "llm_debug.h"
#include "shell.h"

static void save_config(void)
{
    int ret = chat_config_save();

    if (ret != 0) {
        printk("設定無法存檔（錯誤 %d），重開機後會消失\n", ret);
    }
}

static bool copy_argument(char *dst, size_t cap, const char *arg)
{
    if (arg[0] == '\0' || strlen(arg) >= cap) {
        printk("%s\n", arg[0] == '\0' ? "缺少參數，請看 /help" : "太長了");
        return false;
    }
    strcpy(dst, arg);
    return true;
}

static void wifi(const char *arg)
{
    char ssid[sizeof(chat_config.ssid)];
    char password[sizeof(chat_config.password)];

    if (!copy_argument(ssid, sizeof(ssid), arg)
        || console_read_line("密碼（沒有就直接按 Enter）：", password, sizeof(password), true) < 0) {
        return;
    }
    strcpy(chat_config.ssid, ssid);
    strcpy(chat_config.password, password);
    save_config();
    if (IS_ENABLED(CONFIG_WIFI)) {
        chat_wifi_connect();
    }
    printk("連線中，可用 /status 查看\n");
}

static void server(const char *arg)
{
    if (copy_argument(chat_config.server, sizeof(chat_config.server), arg)) {
        chat_config.model[0] = '\0'; /* belongs to the old server */
        save_config();
    }
}

static void models(const char *arg)
{
    ARG_UNUSED(arg);
    agent_list_models();
}

static void model(const char *arg)
{
    if (copy_argument(chat_config.model, sizeof(chat_config.model), arg)) {
        save_config();
    }
}

static void status(const char *arg)
{
    static const char cmd[] = "$ status";

    ARG_UNUSED(arg);
    if (IS_ENABLED(CONFIG_WIFI)) {
        chat_wifi_print_status();
    }
    printk("LLM：%s，模型 %s\n", chat_config.server[0] != '\0' ? chat_config.server : "未設定",
        chat_config.model[0] != '\0' ? chat_config.model : "未選擇");
    printk("%s\n", shell_run(cmd, strlen(cmd), true).output);
}

static void clear(const char *arg)
{
    ARG_UNUSED(arg);
    agent_reset();
    printk("已清除\n");
}

static void debug(const char *arg)
{
    static const char *const modes[] = {
        [LLM_DEBUG_OFF] = "off",
        [LLM_DEBUG_ON] = "on",
        [LLM_DEBUG_RAW] = "raw",
    };

    for (size_t i = 0; i < ARRAY_SIZE(modes); i++) {
        if (strcmp(arg, modes[i]) == 0) {
            llm_debug_set((enum llm_debug_mode)i);
            printk("除錯模式：%s\n", arg);
            return;
        }
    }
    printk("用法：/debug on、/debug raw 或 /debug off\n");
}

static void help(const char *arg);

/* To add a command, add a line */
static const struct {
    const char *name;
    const char *help;
    void (*run)(const char *arg);
} items[] = {
    { "/wifi", "<名稱>     設定 Wi-Fi（接著輸入密碼）", wifi },
    { "/server", "<網址>   設定 LLM，例如 http://192.168.1.10:52625/v1", server },
    { "/models", "         列出模型", models },
    { "/model", "<名稱>    選擇模型", model },
    { "/status", "         連線、溫度、腳位與函式", status },
    { "/clear", "          清除對話記憶", clear },
    { "/debug", "on|raw|off  顯示 LLM 的輸入輸出，raw 為完整 JSON", debug },
    { "/help", "           這個說明", help },
};

static void help(const char *arg)
{
    ARG_UNUSED(arg);
    printk("直接輸入想做的事，例如：開燈、溫度超過 70 度就開燈、現在幾度？\n");
    for (size_t i = 0; i < ARRAY_SIZE(items); i++) {
        printk("  %s %s\n", items[i].name, items[i].help);
    }
    printk("  $ <指令>         直接執行 LLM 用的指令，$ help 列出全部\n");
}

void menu_run(char *line)
{
    char *arg = line + strcspn(line, " ");

    if (*arg != '\0') {
        *arg++ = '\0';
        arg += strspn(arg, " ");
    }
    for (size_t i = 0; i < ARRAY_SIZE(items); i++) {
        if (strcmp(line, items[i].name) == 0) {
            items[i].run(arg);
            return;
        }
    }
    help(arg);
}
