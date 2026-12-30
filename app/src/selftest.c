/* Runtime test: just board-test selftest (board) or just test-qemu.
 *
 * The last part crashes on purpose, first with an illegal instruction and then
 * with an endless loop. The progress is kept in retained memory.
 */
#include "selftest.h"

#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "board.h"
#include "isa.h"
#include "runtime.h"

#define STAGE_MAGIC 0x54455354U
#define LED         PIN_GPIO(DT_CHILD(AGENT_NODE, led))

enum stage {
    STAGE_START,
    STAGE_ILLEGAL_INSN,
    STAGE_HANG,
};

static PORT_RETAINED struct {
    uint32_t magic;
    uint32_t stage;
    uint32_t passed;
    uint32_t failed;
} progress;

static struct fasm as;
static struct runtime_info info;

#define HEAD(name) ".func " name "\n\n" /* the code starts at line 3 */

/* Counts calls in s0, LED on when odd */
#define TOGGLE                                                                                    \
    HEAD("toggle")                                                                        \
    "lw t0, ctx.s0\n"                                                                             \
    "addi t0, t0, 1\n"                                                                            \
    "sw t0, ctx.s0\n"                                                                             \
    "andi t0, t0, 1\n"                                                                            \
    "li a0, led\n"                                                                                \
    "mv a1, t0\n"                                                                                 \
    "call pin_set\n"                                                                              \
    "ret\n"

#define COUNTER(name) HEAD(name) "lw t0, ctx.s0\naddi t0, t0, 1\nsw t0, ctx.s0\nret\n"

static void check(const char *name, bool ok)
{
    printk("[%s] %s\n", ok ? "PASS" : "FAIL", name);
    if (ok) {
        progress.passed++;
    }
    else {
        progress.failed++;
    }
}

/* As a rule with the name of the function */
static enum runtime_err start(const char *src, uint32_t period_ms)
{
    struct runtime_source source = { .s = src, .len = strlen(src) };
    struct rule rule = {
        .kind = RULE_EVERY, .period_ms = period_ms, .num_branches = 1, .branch[0].num_steps = 1,
        .step[0].action = RULE_CALL,
    };
    enum runtime_err err = runtime_check_function(src, strlen(src), &as);
    char name[sizeof(as.name)];
    size_t failed;

    if (err == RUNTIME_OK) {
        strcpy(name, as.name);
        err = runtime_start_rule(name, &rule, &source, 1, &as, &failed);
    }
    if (err == RUNTIME_E_ASM) {
        printk("  line %u %s: %s\n", as.err_line, fasm_err_name(as.err), as.err_msg);
    }
    return err;
}

static enum runtime_err load(const char *src)
{
    return start(src, 10);
}

static bool rejected(const char *src, enum fasm_err err, unsigned int line)
{
    return load(src) == RUNTIME_E_ASM && as.err == err && as.err_line == line;
}

static bool led_is_on(void)
{
    return board_pin_is_on(LED);
}

static void test_once(void)
{
    static const char src[] = ".func once\nlw t0, ctx.s0\naddi t0, t0, 5\nsw t0, ctx.s0\nli a0, led\n"
                              "li a1, 1\ncall pin_set\nret\n";
    static const int32_t args[FN_NUM_STATE] = { 7 };
    enum runtime_err err = runtime_call_function(src, strlen(src), args, &as, &info);

    check("run once", err == RUNTIME_OK && info.last_fail == 0 && info.s[0] == 12 && led_is_on());
    check("nothing of it stays", runtime_functions_used() == 0 && !runtime_find_rule("once", &info));
    board_pin_set(LED, false);
}

static void test_run(void)
{
    int changes = 0;
    int64_t end;
    bool last;

    check("LED is off at first", !led_is_on());
    check("load", start(TOGGLE, 100) == RUNTIME_OK);

    last = led_is_on();
    end = k_uptime_get() + 1000;
    while (k_uptime_get() < end) {
        k_msleep(5);
        if (led_is_on() != last) {
            last = !last;
            changes++;
        }
    }
    printk("  LED changed %d times in 1 s\n", changes);
    check("LED toggles every 100 ms", changes >= 8 && changes <= 12);
    check("state is kept between calls",
        runtime_find_rule("toggle", &info) && info.s[0] == (int32_t)info.runs && info.runs >= 8);
}

/* A call may only change a0, and gets its arguments in order */
static void test_calls(void)
{
    static const char *const regs[] = { "a1", "a2", "a3", "a4", "a5", "a6", "t0", "t1", "t2", "t3",
        "t4", "t5", "t6" };
    static char src[1024];
    int n = snprintf(src, sizeof(src), ".func calls\n");
    static const int32_t no_args[FN_NUM_STATE];
    enum runtime_err err;

    for (size_t i = 0; i < ARRAY_SIZE(regs); i++) {
        n += snprintf(src + n, sizeof(src) - n, "li %s, %d\n", regs[i], 1 << i);
    }
    n += snprintf(src + n, sizeof(src) - n,
        "li a0, led\ncall pin_get\nsw a0, ctx.s1\nli a0, led\ncall pin_set\nsw a0, ctx.s3\n"
        "call pin_get\nsw a0, ctx.s2\nli a0, 0\n");
    for (size_t i = 0; i < ARRAY_SIZE(regs); i++) {
        n += snprintf(src + n, sizeof(src) - n, "add a0, a0, %s\n", regs[i]);
    }
    snprintf(src + n, sizeof(src) - n, "sw a0, ctx.s0\nlw a0, ctx.temp\nsw a0, ctx.s4\nret\n");
    err = runtime_call_function(src, strlen(src), no_args, &as, &info);
    check("calls keep all registers but a0", err == RUNTIME_OK && info.s[0] == (1 << ARRAY_SIZE(regs)) - 1);
    check("calls return results", info.s[1] == 0 && info.s[2] == 1 && info.s[3] == LED);
    board_pin_set(LED, false);
}

static void test_shared_values(void)
{
    static const char reader[] = HEAD("reader") "lw t0, ctx.level\nsw t0, ctx.s0\nli a0, led\nli a1, 1\n"
                                 "call pin_set\nret\n";
    static const char writer[] = HEAD("writer") ".out level\nlw t0, ctx.s0\naddi t0, t0, 1\nsw t0, ctx.s0\n"
                                 "li t1, 3\nblt t0, t1, wait\nsw t0, ctx.level\nwait:\nli t1, 30\n"
                                 "blt t0, t1, ok\nfail 1\nok:\nret\n";
    struct runtime_var var;

    check("a shared value needs a function that writes it", load(reader) == RUNTIME_E_ASM);
    load(writer);
    check("reading and writing functions", load(reader) == RUNTIME_OK);
    k_msleep(150);
    check("the value arrives", runtime_find_rule("reader", &info) && !info.waiting && info.s[0] >= 3 && led_is_on());
    k_msleep(400); /* the writer fails and is stopped */
    check("without a value, the reader waits with its pins off",
        runtime_find_rule("reader", &info) && info.waiting && info.s[0] < 30 && !led_is_on()
            && runtime_get_var(0, &var) && !var.valid && var.writer[0] == '\0');
    load(HEAD("writer2") ".out level\nli t0, 77\nsw t0, ctx.level\nret\n");
    k_msleep(100);
    check("another function can take over", runtime_find_rule("reader", &info) && !info.waiting && info.s[0] == 77);
    runtime_stop_rule("writer");
    runtime_stop_rule("writer2");
    runtime_stop_rule("reader");
    check("unused names are free again", !runtime_get_var(0, &var));
}

static int32_t run(const char *src)
{
    static const int32_t no_args[FN_NUM_STATE];
    enum runtime_err err = runtime_call_function(src, strlen(src), no_args, &as, &info);

    if (err != RUNTIME_OK) {
        printk("  line %u %s: %s\n", as.err_line, fasm_err_name(as.err), as.err_msg);
        return -1;
    }
    return info.s[0];
}

static bool is_timeout(const char *src, uint32_t max_ms)
{
    int64_t start = k_uptime_get();
    uint32_t ms;

    run(src);
    ms = (uint32_t)(k_uptime_get() - start);
    printk("  stopped after %u ms, code %d\n", ms, info.last_fail);
    return info.last_fail == RUNTIME_TIMEOUT && ms <= max_ms;
}

/* Times are only checked roughly: QEMU is not exact */
static void test_loops(void)
{
    int32_t us;

    check("a loop: 1 + 2 + ... + 1000", run(HEAD("sum") "li t0, 1000\nli t1, 0\nagain:\nadd t1, t1, t0\n"
        "addi t0, t0, -1\nbnez t0, again\nsw t1, ctx.s0\nret\n") == 500500);
    check("nested loops, and one that is entered in the middle",
        run(HEAD("nest") "li t0, 0\nli t1, 0\nouter:\nli t2, 0\nj test\ninner:\naddi t0, t0, 1\naddi t2, t2, 1\n"
                         "test:\nblt t2, t1, inner\naddi t1, t1, 1\nli t3, 10\nble t1, t3, outer\nsw t0, ctx.s0\nret\n") == 55);
    us = run(HEAD("delay") "li t0, 100\ncall time_us\nmv t1, a0\nagain:\nli a0, 200\ncall delay_us\naddi t0, t0, -1\n"
                           "bnez t0, again\ncall time_us\nsub t1, a0, t1\nsw t1, ctx.s0\nret\n");
    printk("  100 times delay_us 200: %d us\n", us);
    check("delay_us and time_us", us >= 20000 && us < 25000);
    /* s0: average of a delay of 10 us in 0.01 us, s1: the longest one in us */
    us = run(HEAD("short") "li t0, 1000\nli t2, 0\ncall time_us\nmv t1, a0\nmv t3, a0\nagain:\nli a0, 10\ncall delay_us\n"
                           "call time_us\nsub t4, a0, t3\nmv t3, a0\nble t4, t2, less\nmv t2, t4\nless:\naddi t0, t0, -1\n"
                           "bnez t0, again\nsub t1, a0, t1\nli t0, 10\ndiv t1, t1, t0\nsw t1, ctx.s0\nsw t2, ctx.s1\nret\n");
    printk("  delay_us 10 with time_us: average %d.%02d us, longest %d us\n", us / 100, us % 100, info.s[1]);
    check("delay_us 10", us >= 1000 && us < 3000);
    us = run(HEAD("fast") "li t0, 1000\ncall time_us\nmv t1, a0\nli a0, led\nagain:\nli a0, led\nandi a1, t0, 1\n"
                          "call pin_set\naddi t0, t0, -1\nbnez t0, again\ncall time_us\nsub t1, a0, t1\nsw t1, ctx.s0\nret\n");
    printk("  1000 times pin_set: %d us\n", us);
    check("1000 times pin_set", us > 0 && us < 50000);
    board_pin_set(LED, false);
    check("endless loop", is_timeout(HEAD("endless") "again:\nj again\n", 200));
    check("endless loop with divisions", is_timeout(HEAD("divide") "li t0, -7\nli t1, 3\nagain:\ndiv t2, t0, t1\n"
        "div t2, t0, t1\ndiv t2, t0, t1\ndiv t2, t0, t1\nj again\n", 400));
    check("endless loop with loads", is_timeout(HEAD("loads") "again:\nlw t0, ctx.s0\nmul t0, t0, t0\nsw t0, ctx.s0\n"
        "j again\n", 200));
    check("endless loop with calls", is_timeout(HEAD("wait") "again:\nli a0, 7000\ncall delay_us\nj again\n", 120));
    check("a long delay", is_timeout(HEAD("long") "again:\nli a0, 0x7FFFFFFF\ncall delay_us\nj again\n", 120));
    /* It must leave time for others, until it is stopped after 3 failures */
    load(HEAD("busy") "again:\nj again\n");
    k_msleep(50);
    check("a function that takes too long is stopped", runtime_find_rule("busy", &info));
    k_msleep(1500);
    check("after 3 runs", runtime_find_rule("busy", &info) && info.disabled && info.runs == 3);
    runtime_stop_rule("busy");
}

#if defined(BOARD_ANALOG) && !defined(CONFIG_ADC_EMUL)
#include <zephyr/drivers/gpio.h>

/* The first analog input, on its GPIO: the internal resistors change its voltage */
static int32_t measure(gpio_flags_t pull)
{
    static const struct device *const port = DEVICE_DT_GET(DT_NODELABEL(gpio0));
    int32_t mv = -1;

    gpio_pin_configure(port, 0, GPIO_INPUT | pull);
    k_msleep(5);
    mv = board_sample_analog(0);
    printk("  analog input: %d mV\n", (int)mv);
    return mv;
}

static void test_analog(void)
{
    int32_t high = measure(GPIO_PULL_UP), low = measure(GPIO_PULL_DOWN);
    int us;

    check("analog input at GPIO0 (nothing may be connected)", low >= 0 && low < 300 && high > 2500 && high < 3600);
    gpio_pin_configure(DEVICE_DT_GET(DT_NODELABEL(gpio0)), 0, GPIO_DISCONNECTED);
    /* s1: the highest of 1000 samples */
    us = run(HEAD("samples") "li t0, 1000\nli t2, 0\ncall time_us\nmv t1, a0\nagain:\nli a0, 0\ncall adc_read\n"
                             "ble a0, t2, less\nmv t2, a0\nless:\naddi t0, t0, -1\nbnez t0, again\ncall time_us\n"
                             "sub t1, a0, t1\nsw t1, ctx.s0\nsw t2, ctx.s1\nret\n");
    printk("  1000 times adc_read: %d us\n", us);
    check("1000 times adc_read", us > 0 && us < 100000);
}
#else
static void test_analog(void)
{
}
#endif

static void test_reject(void)
{
    uint32_t runs;

    runtime_find_rule("toggle", &info);
    runs = info.runs;
    check("other pins are rejected",
        rejected(HEAD("other") "li a0, 10\nli a1, 1\ncall pin_set\nret\n", FASM_E_PIN,
            5));
    check("a bad new version is rejected",
        rejected(HEAD("toggle") "li t0, 1\nnope t0\n", FASM_E_INSN, 4));
    k_msleep(300);
    check("the old version keeps running",
        runtime_find_rule("toggle", &info) && info.runs > runs && info.period_ms == 100);
}

static void test_replace(void)
{
    bool ok = true;
    char src[128];

    check("replace", start(TOGGLE, 20) == RUNTIME_OK && runtime_find_rule("toggle", &info)
            && info.period_ms == 20 && info.runs < 5 && runtime_functions_used() == 1);

    /* Every version stores its own number, so a stale one would be noticed */
    for (int i = 1; ok && i <= 1000; i++) {
        snprintf(src, sizeof(src), HEAD("number") "li t0, %d\nsw t0, ctx.s0\nret\n", i * 4097);
        ok = load(src) == RUNTIME_OK;
        for (int wait = 0; ok && wait < 100; wait++) {
            if (runtime_find_rule("number", &info) && info.runs > 0) {
                break;
            }
            k_msleep(1);
        }
        ok = ok && info.runs > 0 && info.s[0] == i * 4097;
        if (!ok) {
            printk("  version %d: runs %u, value %d\n", i, info.runs, info.s[0]);
        }
        else if (i % 250 == 0) {
            printk("  %d replacements\n", i);
        }
    }
    check("1000 replacements each run the new code", ok);
    check("no slots are lost", runtime_functions_used() == 2);
    check("remove", runtime_stop_rule("number") == RUNTIME_OK && !runtime_find_rule("number", &info)
            && runtime_stop_rule("number") == RUNTIME_E_NOT_FOUND);
}

/* The simulator used to judge functions of LLMs must calculate exactly like the CPU */
static void test_simulator(void)
{
    static const char *const ops[] = { "add", "sub", "and", "or", "xor", "sll", "srl", "sra", "slt",
        "sltu", "mul", "div", "divu", "rem", "remu" };
    static const char *const branches[] = { "beq", "bne", "blt", "bge", "bltu", "bgeu" };
    static const uint32_t values[] = { 0, 1, 2, 31, 33, 0x7FF, 0x12345678, 0x7FFFFFFF, 0x80000000,
        0x80000001, 0xFFFFFFF9, 0xFFFFFFFF };
    static char src[2048];
    static struct fsim sim;
    bool ok = true;

    for (size_t i = 0; ok && i < ARRAY_SIZE(values) * ARRAY_SIZE(values); i++) {
        uint32_t a = values[i / ARRAY_SIZE(values)];
        uint32_t b = values[i % ARRAY_SIZE(values)];
        int n = snprintf(src, sizeof(src), HEAD("sim") "li t0, 0x%x\nli t1, 0x%x\nli t2, 0\n"
                                                           "li t3, 31\n", a, b);

        /* t2 = t2 * 31 + result, stored on the way to locate a difference */
        for (size_t k = 0; k < ARRAY_SIZE(ops); k++) {
            n += snprintf(src + n, sizeof(src) - n, "%s t4, t0, t1\nmul t2, t2, t3\nadd t2, t2, t4\n",
                ops[k]);
            if (k % 5 == 4) {
                n += snprintf(src + n, sizeof(src) - n, "sw t2, ctx.s%d\n", (int)k / 5);
            }
        }
        n += snprintf(src + n, sizeof(src) - n,
            "addi t2, t0, -5\nsw t2, ctx.s3\nsrai t2, t0, 7\nxori t2, t2, -300\nsw t2, ctx.s4\n"
            "slti t2, t0, -5\nsltiu t4, t0, -5\nslli t4, t4, 9\nor t2, t2, t4\nsw t2, ctx.s5\n"
            "li t2, 0\n");
        for (size_t k = 0; k < ARRAY_SIZE(branches); k++) {
            n += snprintf(src + n, sizeof(src) - n, "%s t0, t1, l%d\nori t2, t2, %d\nl%d:\n",
                branches[k], (int)k, 1 << k, (int)k);
        }
        snprintf(src + n, sizeof(src) - n, "sw t2, ctx.s6\nli t2, 1\nsw t2, ctx.s7\nret\n");

        ok = load(src) == RUNTIME_OK;
        fsim_init(&sim);
        ok = ok && isa_sim_call(&sim, &names_env, as.code, as.num_words) == 0;
        for (int wait = 0; ok && wait < 100; wait++) {
            if (runtime_find_rule("sim", &info) && info.runs > 0) {
                break;
            }
            k_msleep(1);
        }
        ok = ok && info.s[7] == 1
            && memcmp(info.s, &sim.ctx[offsetof(struct fn_ctx, s) / 4], sizeof(info.s)) == 0;
        if (!ok) {
            printk("  0x%x and 0x%x:\n", a, b);
            for (int k = 0; k < FN_NUM_STATE; k++) {
                printk("  s%d CPU 0x%x simulator 0x%x\n", k, info.s[k],
                    sim.ctx[offsetof(struct fn_ctx, s) / 4 + k]);
            }
        }
    }
    runtime_stop_rule("sim");
    check("simulator calculates like the CPU (144 value pairs)", ok);
}

static void test_fail(void)
{
    uint32_t runs;

    /* Takes over the LED, switches it on and then fails */
    runtime_stop_rule("toggle");
    check("remove switches the pin off", !led_is_on());
    load(COUNTER("counter"));
    check("load failing function", start(HEAD("bad") "li a0, led\nli a1, 1\ncall pin_set\n"
                                                        "fail 42\n", 20) == RUNTIME_OK);
    k_msleep(15);
    check("failing function switched the LED on", led_is_on());
    k_msleep(200);
    check("disabled after 3 failures", runtime_find_rule("bad", &info) && info.disabled
            && info.runs == 3 && info.fails == 3 && info.last_fail == 42);
    check("its LED is off again", !led_is_on());
    runtime_find_rule("counter", &info);
    runs = info.runs;
    k_msleep(100);
    check("other functions keep running", runtime_find_rule("counter", &info) && info.runs > runs);
    check("its pin can be used again", start(TOGGLE, 100) == RUNTIME_OK);

    runtime_stop_rule("bad");
    runtime_stop_rule("counter");
    runtime_stop_rule("toggle");
}

static void test_full(void)
{
    static const char *const src[] = { COUNTER("f0"), COUNTER("f1"), COUNTER("f2"), COUNTER("f3"),
        COUNTER("f4"), COUNTER("f5"), COUNTER("f6"), COUNTER("f7") };
    static const int32_t one[FN_NUM_STATE] = { 1 };
    bool ok = true;

    for (size_t i = 0; i < ARRAY_SIZE(src); i++) {
        ok = ok && load(src[i]) == RUNTIME_OK;
    }
    k_msleep(200);
    for (size_t i = 0; i < ARRAY_SIZE(src); i++) {
        ok = ok && runtime_get_rule(i, &info) && info.runs >= 10 && info.s[0] == (int32_t)info.runs;
    }
    check("8 functions run at the same time", ok);
    check("a 9th is refused", load(COUNTER("f8")) == RUNTIME_E_FULL);
    check("replacing still works when full", load(src[3]) == RUNTIME_OK);
    check("so does running once", runtime_call_function(src[0], strlen(src[0]), one, &as, &info) == RUNTIME_OK && info.s[0] == 2);

    for (size_t i = 0; i < ARRAY_SIZE(src); i++) {
        char name[] = { 'f', (char)('0' + i), '\0' };

        runtime_stop_rule(name);
    }
    check("all slots are free again", runtime_functions_used() == 0);
}

static void crash_on_purpose(enum stage stage, const char *name, uint32_t insn)
{
    printk("\nCrashing on purpose (%s), the board reboots...\n", name);
    k_msleep(200); /* send the buffered output */
    progress.stage = stage;
    runtime_inject(name, &insn, 1);
    k_sleep(K_SECONDS(5));
    check("reboot after a crash", false);
}

void selftest_run(const struct crash_info *crash)
{
    if (progress.magic != STAGE_MAGIC || progress.stage > STAGE_HANG) {
        memset(&progress, 0, sizeof(progress));
        progress.magic = STAGE_MAGIC;
    }

    switch (progress.stage) {
    case STAGE_START:
        progress.passed = 0;
        progress.failed = 0;
        printk("\n===== Runtime self-test =====\n");
        test_once();
        test_calls();
        test_shared_values();
        test_loops();
    test_analog();
        test_run();
        test_reject();
        test_replace();
        test_simulator();
        test_fail();
        test_full();
        if (!IS_ENABLED(CONFIG_SOC_FAMILY_ESPRESSIF_ESP32)) {
            printk("[SKIP] crash tests: QEMU has no watchdog or retained memory\n");
            break;
        }
        crash_on_purpose(STAGE_ILLEGAL_INSN, "illegal", 0x00000000);
        break;

    case STAGE_ILLEGAL_INSN:
        check("illegal instruction: rebooted and reported",
            crash->kind == CRASH_FAULT && strcmp(crash->name, "illegal") == 0
                && crash->cause == 2);
        crash_on_purpose(STAGE_HANG, "hang", 0x0000006F /* jump to itself */);
        break;

    case STAGE_HANG:
        check("endless loop: rebooted and reported",
            crash->kind == CRASH_HANG && strcmp(crash->name, "hang") == 0);
        break;
    }

    check("nothing is loaded after a crash", runtime_functions_used() == 0);
    progress.stage = STAGE_START;
    printk("\n===== SELFTEST %s: %u passed, %u failed =====\n",
        progress.failed == 0 ? "PASSED" : "FAILED", progress.passed, progress.failed);
}
