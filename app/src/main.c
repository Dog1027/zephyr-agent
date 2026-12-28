#include <string.h>

#include <zephyr/app_version.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "board.h"
#include "crash.h"
#include "hwtest.h"
#include "runtime.h"
#include "selftest.h"

LOG_MODULE_REGISTER(app, LOG_LEVEL_INF);

#define STATUS_SECONDS 5

/* Until functions can be sent over USB */
static const char demo[] = ".func   blink\n"
                           ".period 500\n"
                           "        lw   t0, ctx.s0\n"
                           "        xori t0, t0, 1\n"
                           "        sw   t0, ctx.s0\n"
                           "        beq  t0, zero, off\n"
                           "        li   t1, 0x100          # GPIO8, active low\n"
                           "        sw   t1, GPIO_OUT_W1TC\n"
                           "        ret\n"
                           "off:\n"
                           "        li   t1, 0x100\n"
                           "        sw   t1, GPIO_OUT_W1TS\n"
                           "        ret\n";

static void load_demo(void)
{
    static struct rvasm as;
    enum runtime_err err = runtime_load(demo, strlen(demo), &as);

    if (err == RUNTIME_OK) {
        LOG_INF("Loaded %s: %u bytes, every %u ms", as.name, (unsigned int)(as.num_words * 4),
            as.period_ms);
    }
    else {
        LOG_ERR("Demo not loaded (%d): line %u %s: %s", err, as.err_line, rvasm_err_name(as.err),
            as.err_msg);
    }
}

static void print_status(int32_t temp)
{
    struct runtime_info info;

    LOG_INF("Uptime %u s, %d C", (unsigned int)(k_uptime_get() / 1000), temp);
    for (size_t i = 0; i < RUNTIME_MAX_FUNCS; i++) {
        if (runtime_get(i, &info)) {
            LOG_INF("  %s: %s, every %u ms, %u runs, %u failures", info.name,
                info.disabled ? "disabled" : "running", info.period_ms, info.runs, info.fails);
        }
    }
}

int main(void)
{
    struct crash_info crash;
    int32_t temp = 0;
    int ret;

    if (IS_ENABLED(CONFIG_APP_HW_TEST)) {
        hwtest_run();
    }

    crash_boot(&crash);
    ret = board_init();
    if (ret == 0 && board_read_temp(&temp) == 0) {
        runtime_set_temp(temp);
    }
    if (ret == 0) {
        ret = runtime_init();
    }

    /* Time for the USB port to come back and the monitor to attach */
    k_sleep(K_SECONDS(2));
    LOG_INF("App v%s running on %s", APP_VERSION_STRING, CONFIG_BOARD_TARGET);
    if (ret != 0) {
        LOG_ERR("Init failed: %d", ret);
        return ret;
    }
    if (crash.kind != CRASH_NONE) {
        LOG_ERR("Last run ended with a %s in %s, mepc 0x%08x, mcause %u",
            crash.kind == CRASH_FAULT ? "fault" : "hang",
            crash.name[0] != '\0' ? crash.name : "the firmware", crash.mepc, crash.mcause);
    }

    if (IS_ENABLED(CONFIG_APP_SELFTEST)) {
        selftest_run(&crash);
        crash.kind = CRASH_NONE; /* it was on purpose */
    }

    if (crash.kind == CRASH_NONE) {
        load_demo();
    }
    else {
        LOG_WRN("Not loading any functions. Reset the board to try again.");
    }

    for (int seconds = 0;; seconds++) {
        if (board_read_temp(&temp) == 0) {
            runtime_set_temp(temp);
        }
        if (seconds % STATUS_SECONDS == 0) {
            print_status(temp);
        }
        k_sleep(K_SECONDS(1));
    }
}
