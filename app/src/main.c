/* Chat over the serial console: see README.md */
#include <string.h>

#include <zephyr/app_version.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "agent.h"
#include "board.h"
#include "chat_config.h"
#include "chat_wifi.h"
#include "console.h"
#include "crash.h"
#include "hwtest.h"
#include "inputs.h"
#include "memory_store.h"
#include "menu.h"
#include "runtime.h"
#include "selftest.h"

int main(void)
{
    static const char wide_mark[] = "！"; /* from a Chinese keyboard */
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
    inputs_start();

    if (IS_ENABLED(CONFIG_APP_SELFTEST)) {
        k_sleep(K_SECONDS(2)); /* time for the monitor to attach */
        selftest_run(&crash);
        return 0;
    }

    ret = chat_config_load();
    memory_load();
    if (IS_ENABLED(CONFIG_WIFI)) {
        chat_wifi_init();
        chat_wifi_connect();
    }

    k_sleep(K_SECONDS(2));
    printk("\n" PORT_NAME " agent v%s，輸入 /help 查看說明\n", APP_VERSION_STRING);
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
            menu_run(line);
        }
        else if (line[0] == '!') {
            agent_run_command(line + 1);
        }
        else if (strncmp(line, wide_mark, strlen(wide_mark)) == 0) {
            agent_run_command(line + strlen(wide_mark));
        }
        else {
            agent_chat(line);
        }
    }
}
