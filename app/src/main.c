/* Chat over the serial console: see README.md */
#include <string.h>

#include <zephyr/app_version.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "agent.h"
#include "board.h"
#include "chat_config.h"
#include "console.h"
#include "crash.h"
#include "hwtest.h"
#include "runtime.h"
#include "selftest.h"
#include "shell.h"
#include "tools.h"
#include "chat_wifi.h"

#define TEMP_PERIOD K_SECONDS(1)

static const char help[] = "直接輸入想做的事，例如：開燈、溫度超過 70 度就開燈、現在幾度？\n"
                           "  /wifi <名稱>     設定 Wi-Fi（接著輸入密碼）\n"
                           "  /server <網址>   設定 LLM，例如 http://192.168.1.10:52625/v1\n"
                           "  /models          列出模型\n"
                           "  /model <名稱>    選擇模型\n"
                           "  /status          連線、溫度、腳位與函式\n"
                           "  /remove <名稱>   移除函式（不經過 LLM）\n"
                           "  /clear           清除對話記憶\n"
                           "  /debug on|raw|off  顯示 LLM 的輸入輸出，raw 為完整 JSON\n"
                           #ifdef CONFIG_APP_LLM_SHELL
                           "  $ <指令>         直接執行 LLM 用的指令，$ help 列出全部\n"
#endif
                           "  /help            這個說明\n";

static void temp_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(temp_work, temp_work_fn);

static void temp_work_fn(struct k_work *work)
{
    int32_t temp;

    ARG_UNUSED(work);
    if (board_read_temp(&temp) == 0) {
        runtime_set_temp(temp);
    }
    k_work_schedule(&temp_work, TEMP_PERIOD);
}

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

static void print_status(void)
{
    static char status[1024];

    if (IS_ENABLED(CONFIG_WIFI)) {
        chat_wifi_print_status();
    }
    printk("LLM：%s，模型 %s\n", chat_config.server[0] != '\0' ? chat_config.server : "未設定",
        chat_config.model[0] != '\0' ? chat_config.model : "未選擇");
    tools_status(status, sizeof(status));
    printk("%s", status);
}

static void command(char *line)
{
    char *arg = line + strcspn(line, " ");

    if (*arg != '\0') {
        *arg++ = '\0';
        arg += strspn(arg, " ");
    }

    if (strcmp(line, "/wifi") == 0) {
        char ssid[sizeof(chat_config.ssid)];
        char password[sizeof(chat_config.password)];

        if (copy_argument(ssid, sizeof(ssid), arg)
            && console_read_line("密碼（沒有就直接按 Enter）：", password, sizeof(password), true)
                >= 0) {
            strcpy(chat_config.ssid, ssid);
            strcpy(chat_config.password, password);
            save_config();
            if (IS_ENABLED(CONFIG_WIFI)) {
                chat_wifi_connect();
            }
            printk("連線中，可用 /status 查看\n");
        }
    }
    else if (strcmp(line, "/server") == 0) {
        if (copy_argument(chat_config.server, sizeof(chat_config.server), arg)) {
            chat_config.model[0] = '\0'; /* belongs to the old server */
            save_config();
        }
    }
    else if (strcmp(line, "/models") == 0) {
        agent_list_models();
    }
    else if (strcmp(line, "/model") == 0) {
        if (copy_argument(chat_config.model, sizeof(chat_config.model), arg)) {
            save_config();
        }
    }
    else if (strcmp(line, "/status") == 0) {
        print_status();
    }
    else if (strcmp(line, "/remove") == 0) {
        printk("%s\n", runtime_remove(arg) == RUNTIME_OK ? "已移除" : "沒有這個函式");
    }
    else if (strcmp(line, "/clear") == 0) {
        agent_reset();
        printk("已清除\n");
    }
    else if (strcmp(line, "/debug") == 0) {
        if (strcmp(arg, "on") == 0) {
            agent_set_debug(AGENT_DEBUG_ON);
        }
        else if (strcmp(arg, "raw") == 0) {
            agent_set_debug(AGENT_DEBUG_RAW);
        }
        else if (strcmp(arg, "off") == 0) {
            agent_set_debug(AGENT_DEBUG_OFF);
        }
        else {
            printk("用法：/debug on、/debug raw 或 /debug off\n");
            return;
        }
        printk("除錯模式：%s\n", arg);
    }
    else {
        printk("%s", help);
    }
}

int main(void)
{
    static char line[512];
    struct crash_info crash;
    int ret;

    if (IS_ENABLED(CONFIG_APP_HW_TEST)) {
        hwtest_run();
    }

    crash_boot(&crash);
    ret = board_init();
    if (ret == 0) {
        ret = runtime_init();
    }
    if (ret != 0) {
        printk("Init failed: %d\n", ret);
        return ret;
    }
    k_work_schedule(&temp_work, K_NO_WAIT);

    if (IS_ENABLED(CONFIG_APP_SELFTEST)) {
        k_sleep(K_SECONDS(2)); /* time for the monitor to attach */
        selftest_run(&crash);
        return 0;
    }

    ret = chat_config_load();
    if (IS_ENABLED(CONFIG_WIFI)) {
        chat_wifi_init();
        chat_wifi_connect();
    }

    k_sleep(K_SECONDS(2));
    printk("\nESP32-C3 agent v%s，輸入 /help 查看說明\n", APP_VERSION_STRING);
    if (ret != 0) {
        printk("無法讀取設定（錯誤 %d）\n", ret);
    }
    if (crash.kind != CRASH_NONE) {
        printk("上次因為%s而重開機（%s，pc 0x%08x，cause %u），函式都已清除\n",
            crash.kind == CRASH_FAULT ? "錯誤" : "卡死",
            crash.name[0] != '\0' ? crash.name : "韌體本身", (unsigned int)crash.pc,
            (unsigned int)crash.cause);
    }

    while (true) {
        if (console_read_line("> ", line, sizeof(line), false) <= 0) {
            continue;
        }
        if (line[0] == '/') {
            command(line);
        }
        else if (IS_ENABLED(CONFIG_APP_LLM_SHELL) && line[0] == '$') {
            enum tools_status status;

            printk("%s\n", shell_run(line, strlen(line), true, &status));
        }
        else {
            agent_chat(line);
        }
    }
}
