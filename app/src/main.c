/* Chat over the serial console: see README.md */
#include <string.h>

#include <zephyr/app_version.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "agent.h"
#include "board.h"
#include "chat_config.h"
#include "chat_wifi.h"
#include "clock.h"
#include "console.h"
#include "crash.h"
#include "devices.h"
#include "function_list.h"
#include "memory_list.h"
#include "menu.h"
#include "rule_list.h"
#include "runtime.h"
#include "selftest.h"
#include "shell.h"

/* Runs their commands again, without asking the user */
static void start_saved_rules(void)
{
    static char command[RULE_LIST_MAX_COMMAND + 1];
    uint32_t left = BIT_MASK(RULE_LIST_MAX), before;
    bool last = false;

    BUILD_ASSERT(RULE_LIST_MAX < 32);
    console_set_unattended(true);
    /* One that reads a shared value can only start after the one that provides it */
    while (left != 0) {
        before = left;
        for (size_t i = 0; i < RULE_LIST_MAX; i++) {
            const char *name = (left & BIT(i)) != 0 ? rule_list_name(i) : NULL;
            struct shell_result result;

            if (name == NULL) {
                left &= ~BIT(i);
                continue;
            }
            strcpy(command, rule_list_command(name)); /* starting it writes to the list */
            result = shell_run(command, strlen(command), true);
            if (!result.failed) {
                printk("Started %s\n", name);
            }
            else if (last) {
                printk("%s was not started: %s\n", name, result.output);
            }
            if (!result.failed || last) {
                left &= ~BIT(i);
            }
        }
        last = left == before;
    }
    console_set_unattended(false);
}

int main(void)
{
    static const char wide_mark[] = "\uff01"; /* full width !, as some input methods write it */
    static char line[512];
    struct crash_info crash;
    bool has_rules;
    int ret;

    crash_boot(&crash);
    ret = board_init();
    if (ret == 0) {
        devices_init();
        ret = runtime_init();
    }
    if (ret != 0) {
        printk("Init failed: %d\n", ret);
        return ret;
    }

    if (IS_ENABLED(CONFIG_APP_SELFTEST)) {
        k_sleep(K_SECONDS(2)); /* time for the monitor to attach */
        selftest_run(&crash);
        return 0;
    }

    ret = chat_config_load();
    clock_set_zone(chat_config.timezone);
    clock_start();
    memory_list_load();
    function_list_load();
    has_rules = rule_list_load();
    console_on_idle(rule_list_forget_finished);
    if (IS_ENABLED(CONFIG_WIFI)) {
        chat_wifi_init();
        chat_wifi_connect();
    }

    k_sleep(K_SECONDS(2));
    printk("\n" PORT_NAME " agent v%s, type /help for help\n", APP_VERSION_STRING);
    if (ret != 0) {
        printk("Cannot read the settings (error %d)\n", ret);
    }
    if (crash.kind == CRASH_BROWNOUT) {
        printk("Restarted because the supply voltage was too low\n");
    }
    else if (crash.kind != CRASH_NONE) {
        printk("Restarted after a %s (%s, pc 0x%08x, cause %u).\n",
            crash.kind == CRASH_FAULT ? "fault" : "hang",
            crash.name[0] != '\0' ? crash.name : "the firmware itself", (unsigned int)crash.pc,
            (unsigned int)crash.cause);
    }

    /* Not again what may have caused the restart, or it would never end. By now the inputs are
     * read as well.
     */
    if (crash.kind != CRASH_BROWNOUT && crash.name[0] == '\0') {
        start_saved_rules();
    }
    else if (has_rules) {
        printk("The saved rules were not started because of this, see /status. Restart the board to start them\n");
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
