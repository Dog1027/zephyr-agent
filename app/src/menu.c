#include "menu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "agent.h"
#include "board.h"
#include "chat_config.h"
#include "chat_wifi.h"
#include "clock.h"
#include "console.h"
#include "llm_debug.h"
#include "names.h"
#include "shell.h"

static void save_config(void)
{
    int ret = chat_config_save();

    if (ret != 0) {
        printk("Cannot save the settings (error %d), they are lost after a restart\n", ret);
    }
}

static bool copy_argument(char *dst, size_t cap, const char *arg)
{
    if (arg[0] == '\0' || strlen(arg) >= cap) {
        printk("%s\n", arg[0] == '\0' ? "The argument is missing, see /help" : "This is too long");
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
        || console_read_line("Password (just press Enter if there is none): ", password, sizeof(password), true) < 0) {
        return;
    }
    strcpy(chat_config.ssid, ssid);
    strcpy(chat_config.password, password);
    save_config();
    if (IS_ENABLED(CONFIG_WIFI)) {
        chat_wifi_connect();
    }
    printk("Connecting, see /status\n");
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

static void timezone(const char *arg)
{
    char text[64];

    if (!clock_set_zone(arg) || arg[0] == '\0') {
        clock_set_zone(chat_config.timezone);
        printk("Usage: /timezone +8, also with minutes: /timezone +5:30\n");
    }
    else if (copy_argument(chat_config.timezone, sizeof(chat_config.timezone), arg)) {
        save_config();
    }
    clock_format(text, sizeof(text));
    printk("Time: %s\n", text);
}

static void status(const char *arg)
{
    static const char cmd[] = "status";

    ARG_UNUSED(arg);
    if (IS_ENABLED(CONFIG_WIFI)) {
        chat_wifi_print_status();
    }
    printk("LLM: %s, model %s\n", chat_config.server[0] != '\0' ? chat_config.server : "not set",
        chat_config.model[0] != '\0' ? chat_config.model : "not chosen");
    printk("%s\n", shell_run(cmd, strlen(cmd), true).output);
}

static void clear(const char *arg)
{
    ARG_UNUSED(arg);
    agent_reset();
    printk("Cleared\n");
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
            printk("Debug mode: %s\n", arg);
            return;
        }
    }
    printk("Usage: /debug on, /debug raw or /debug off\n");
}

#ifdef CONFIG_GPIO_EMUL
/* For the tests in QEMU: "button on", "temp 45", "analog0 1500", "co2 900", "time 1767081595" */
static void simulate(const char *arg)
{
    char name[24];
    const struct fasm_pin *pin;

    snprintf(name, sizeof(name), "%.*s", (int)strcspn(arg, " "), arg);
    if (strcmp(name, "temp") == 0) {
        board_simulate_temp((int32_t)strtol(arg + strlen(name), NULL, 10));
    }
    if (strcmp(name, "time") == 0) {
        clock_set(strtoll(arg + strlen(name), NULL, 10));
    }
#if defined(BOARD_ANALOG) && defined(CONFIG_ADC_EMUL)
    board_simulate_analog(name, (int32_t)strtol(arg + strlen(name), NULL, 10));
#endif
#if defined(BOARD_SENSORS) && defined(CONFIG_SENSOR_GENERIC_EMUL)
    board_simulate_sensor(name, (int32_t)strtol(arg + strlen(name), NULL, 10));
#endif
    pin = names_find_pin(name);
    if (pin != NULL) {
        board_simulate_input(pin->gpio, strstr(arg, " on") != NULL);
    }
}
#endif

static void help(const char *arg);

/* To add a command, add a line */
static const struct {
    const char *name;
    const char *help;
    void (*run)(const char *arg);
} items[] = {
    { "/wifi", "<name>     set up Wi-Fi (then asks for the password)", wifi },
    { "/server", "<url>    set the LLM server, for example http://192.168.1.10:52625/v1", server },
    { "/models", "         list the models", models },
    { "/model", "<name>    choose a model", model },
    { "/timezone", "+8     set the time zone", timezone },
    { "/status", "         connection, temperature, pins and functions", status },
    { "/clear", "          forget this conversation", clear },
    { "/debug", "on|raw|off  show what goes to and comes from the LLM, raw: as JSON", debug },
    { "/help", "           this help", help },
#ifdef CONFIG_GPIO_EMUL
    { "/sim", "PIN on|off, temp N, analog0 N   simulate an input", simulate },
#endif
};

static void help(const char *arg)
{
    ARG_UNUSED(arg);
    printk("Just type what you want, for example: turn on the LED, turn it on above 70 degrees, how warm is it?\n");
    for (size_t i = 0; i < ARRAY_SIZE(items); i++) {
        printk("  %s %s\n", items[i].name, items[i].help);
    }
    printk("  ! <command>      run a command of the LLM yourself, ! help lists them all\n");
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
