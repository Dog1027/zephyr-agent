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
#include "function/function_exec.h"
#include "function/isa.h"
#include "rule/runtime.h"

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
static struct runtime_info info; /* of a rule */
static struct function_outcome state; /* of its function, or of one that ran once */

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
    "call set_pin\n"                                                                              \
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

enum result { OK, REJECTED, FULL };

static enum result assemble(const char *src)
{
    if (fasm_assemble(&as, &fn_env, src, strlen(src)) != FASM_OK) {
        printk("  line %u %s: %s\n", as.err_line, fasm_err_name(as.err), as.err_msg);
        return REJECTED;
    }
    return OK;
}

/* Runs what is in as as a rule with the name of the function */
static enum result start_rule(uint32_t period_ms)
{
    struct rule rule = {
        .kind = RULE_EVERY, .period_ms = period_ms, .num_branches = 1, .branch[0].num_steps = 1,
        .step[0].action = RULE_CALL,
    };
    struct rule_calls calls = { .num = 1 };
    uint8_t slots[RULE_MAX_CALLS];
    int slot = function_install(&as);

    if (slot < 0) {
        return FULL;
    }
    slots[0] = (uint8_t)slot;
    strcpy(calls.call[0].name, as.name);
    return runtime_start_rule(as.name, &rule, &calls, slots) == RUNTIME_OK ? OK : FULL;
}

static enum result start(const char *src, uint32_t period_ms)
{
    enum result result = assemble(src);

    return result == OK ? start_rule(period_ms) : result;
}

static enum result load(const char *src)
{
    return start(src, 10);
}

static enum result run_once(const char *src, const int32_t args[FASM_MAX_ARGS])
{
    enum result result = assemble(src);

    if (result == OK) {
        function_run_once(&as, args, &state);
    }
    return result;
}

static bool find_rule(const char *name)
{
    if (!runtime_find_rule(name, &info)) {
        return false;
    }
    function_get_outcome(info.slot[0], &state);
    return true;
}

static bool rejected(const char *src, enum fasm_err err, unsigned int line)
{
    return load(src) == REJECTED && as.err == err && as.err_line == line;
}

static bool led_is_on(void)
{
    return board_pin_is_on(LED);
}

static void test_once(void)
{
    static const char src[] = ".func once\nlw t0, ctx.s0\naddi t0, t0, 5\nsw t0, ctx.s0\nli a0, led\n"
                              "li a1, 1\ncall set_pin\nret\n";
    static const int32_t args[FASM_MAX_ARGS] = { 7 };
    enum result err = run_once(src, args);

    check("run once", err == OK && state.status == 0 && state.s[0] == 5 && led_is_on());
    check("nothing of it stays", functions_in_use() == 0 && !find_rule("once"));
    board_pin_set(LED, false);
}

static void test_run(void)
{
    int changes = 0;
    int64_t end;
    bool last;

    check("LED is off at first", !led_is_on());
    check("load", start(TOGGLE, 100) == OK);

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
        find_rule("toggle") && state.s[0] == (int32_t)info.runs && info.runs >= 8);
}

/* A call may only change a0, and gets its arguments in order */
static void test_calls(void)
{
    static const char *const regs[] = { "a1", "a2", "a3", "a4", "a5", "a6", "t0", "t1", "t2", "t3",
        "t4", "t5", "t6" };
    static char src[1024];
    int n = snprintf(src, sizeof(src), ".func calls\n");
    static const int32_t no_args[FASM_MAX_ARGS];
    enum result err;

    for (size_t i = 0; i < ARRAY_SIZE(regs); i++) {
        n += snprintf(src + n, sizeof(src) - n, "li %s, %d\n", regs[i], 1 << i);
    }
    n += snprintf(src + n, sizeof(src) - n,
        "li a0, led\ncall read_pin\nsw a0, ctx.s1\nli a0, led\ncall set_pin\nsw a0, ctx.s3\nli a0, led\n"
        "call read_pin\nsw a0, ctx.s2\nli a0, 0\n");
    for (size_t i = 0; i < ARRAY_SIZE(regs); i++) {
        n += snprintf(src + n, sizeof(src) - n, "add a0, a0, %s\n", regs[i]);
    }
    snprintf(src + n, sizeof(src) - n, "sw a0, ctx.s0\nret\n");
    err = run_once(src, no_args);
    check("calls keep all registers but a0", err == OK && state.s[0] == (1 << ARRAY_SIZE(regs)) - 1);
    check("calls return results", state.s[1] == 0 && state.s[2] == 1 && state.s[3] == 0);
    board_pin_set(LED, false);
}

static bool returns(const char *src, int32_t status, int32_t result)
{
    static const int32_t args[FASM_MAX_ARGS] = { 3, 4 };

    return run_once(src, args) == OK && state.status == status
        && state.result == result;
}

static void test_results(void)
{
    check("the result is in a0", returns(HEAD("mul") "mul a0, a0, a1\nret\n", 0, 12));
    check("a negative result", returns(HEAD("negative") "li a0, -1\nret\n", 0, -1));
    check("other arguments are kept", returns(HEAD("second") "li a0, 7\ncall read_time_us\nmv a0, a1\nret\n", 0, 4));
    check("fail", returns(HEAD("failing") "li a0, 7\nfail 200\n", 200, 7));
}

static int32_t run(const char *src)
{
    static const int32_t no_args[FASM_MAX_ARGS];
    enum result err = run_once(src, no_args);

    if (err != OK) {
        printk("  line %u %s: %s\n", as.err_line, fasm_err_name(as.err), as.err_msg);
        return -1;
    }
    return state.s[0];
}

static bool is_timeout(const char *src, uint32_t max_ms)
{
    int64_t start = k_uptime_get();
    uint32_t ms;

    run(src);
    ms = (uint32_t)(k_uptime_get() - start);
    printk("  stopped after %u ms, code %d\n", ms, state.status);
    return state.status == FUNCTIONS_TIMEOUT && ms <= max_ms;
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
    us = run(HEAD("delay") "li t0, 100\ncall read_time_us\nmv t1, a0\nagain:\nli a0, 200\ncall wait_us\naddi t0, t0, -1\n"
                           "bnez t0, again\ncall read_time_us\nsub t1, a0, t1\nsw t1, ctx.s0\nret\n");
    printk("  100 times wait_us 200: %d us\n", us);
    check("wait_us and read_time_us", us >= 20000 && us < 25000);
    /* s0: average of a delay of 10 us in 0.01 us, s1: the longest one in us */
    us = run(HEAD("short") "li t0, 1000\nli t2, 0\ncall read_time_us\nmv t1, a0\nmv t3, a0\nagain:\nli a0, 10\ncall wait_us\n"
                           "call read_time_us\nsub t4, a0, t3\nmv t3, a0\nble t4, t2, less\nmv t2, t4\nless:\naddi t0, t0, -1\n"
                           "bnez t0, again\nsub t1, a0, t1\nli t0, 10\ndiv t1, t1, t0\nsw t1, ctx.s0\nsw t2, ctx.s1\nret\n");
    printk("  wait_us 10 with read_time_us: average %d.%02d us, longest %d us\n", us / 100, us % 100, state.s[1]);
    check("wait_us 10", us >= 1000 && us < 3000);
    us = run(HEAD("fast") "li t0, 1000\ncall read_time_us\nmv t1, a0\nli a0, led\nagain:\nli a0, led\nandi a1, t0, 1\n"
                          "call set_pin\naddi t0, t0, -1\nbnez t0, again\ncall read_time_us\nsub t1, a0, t1\nsw t1, ctx.s0\nret\n");
    printk("  1000 times set_pin: %d us\n", us);
    check("1000 times set_pin", us > 0 && us < 50000);
    board_pin_set(LED, false);
    us = run(HEAD("pulse") "call read_time_us\nmv t1, a0\nli a0, led\nli a1, 1\nli a2, 3000\ncall send_pulse_us\n"
                           "call read_time_us\nsub t1, a0, t1\nsw t1, ctx.s0\nret\n");
    check("send_pulse_us, and the pin is off again", us >= 3000 && us < 4000 && !led_is_on());
    run(HEAD("low") "li a0, led\nli a1, 0\nli a2, 10\ncall send_pulse_us\nret\n");
    check("send_pulse_us, off and on again", led_is_on());
    board_pin_set(LED, false);
    check("endless loop", is_timeout(HEAD("endless") "again:\nj again\n", 200));
    check("endless loop with divisions", is_timeout(HEAD("divide") "li t0, -7\nli t1, 3\nagain:\ndiv t2, t0, t1\n"
        "div t2, t0, t1\ndiv t2, t0, t1\ndiv t2, t0, t1\nj again\n", 400));
    check("endless loop with loads", is_timeout(HEAD("loads") "again:\nlw t0, ctx.s0\nmul t0, t0, t0\nsw t0, ctx.s0\n"
        "j again\n", 200));
    check("endless loop with calls", is_timeout(HEAD("wait") "again:\nli a0, 7000\ncall wait_us\nj again\n", 120));
    check("a long delay", is_timeout(HEAD("long") "again:\nli a0, 0x7FFFFFFF\ncall wait_us\nj again\n", 120));
    /* It must leave time for others, until it is stopped after 3 failures */
    load(HEAD("busy") "again:\nj again\n");
    k_msleep(50);
    check("a function that takes too long is stopped", find_rule("busy"));
    k_msleep(1500);
    check("after 3 runs", find_rule("busy") && info.disabled && info.runs == 3);
    runtime_stop_rule("busy");
}

#if AGENT_NUM_ANALOG > 0 && !defined(CONFIG_ADC_EMUL)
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
    us = run(HEAD("samples") "li t0, 1000\nli t2, 0\ncall read_time_us\nmv t1, a0\nagain:\nli a0, 0\ncall read_analog_mv\n"
                             "ble a0, t2, less\nmv t2, a0\nless:\naddi t0, t0, -1\nbnez t0, again\ncall read_time_us\n"
                             "sub t1, a0, t1\nsw t1, ctx.s0\nsw t2, ctx.s1\nret\n");
    printk("  1000 times read_analog_mv: %d us\n", us);
    check("1000 times read_analog_mv", us > 0 && us < 100000);
}
#else
static void test_analog(void)
{
}
#endif

static void test_reject(void)
{
    uint32_t runs;

    find_rule("toggle");
    runs = info.runs;
    check("other pins are rejected",
        rejected(HEAD("other") "li a0, 10\nli a1, 1\ncall set_pin\nret\n", FASM_E_PIN,
            5));
    check("a bad new version is rejected",
        rejected(HEAD("toggle") "li t0, 1\nnope t0\n", FASM_E_INSN, 4));
    k_msleep(300);
    check("the old version keeps running",
        find_rule("toggle") && info.runs > runs && info.period_ms == 100);
}

static void test_replace(void)
{
    bool ok = true;
    char src[128];

    check("replace", start(TOGGLE, 20) == OK && find_rule("toggle")
            && info.period_ms == 20 && info.runs < 5 && functions_in_use() == 1);

    /* Every version stores its own number, so a stale one would be noticed */
    for (int i = 1; ok && i <= 1000; i++) {
        snprintf(src, sizeof(src), HEAD("number") "li t0, %d\nsw t0, ctx.s0\nret\n", i * 4097);
        ok = load(src) == OK;
        for (int wait = 0; ok && wait < 100; wait++) {
            if (find_rule("number") && info.runs > 0) {
                break;
            }
            k_msleep(1);
        }
        ok = ok && info.runs > 0 && state.s[0] == i * 4097;
        if (!ok) {
            printk("  version %d: runs %u, value %d\n", i, info.runs, state.s[0]);
        }
        else if (i % 250 == 0) {
            printk("  %d replacements\n", i);
        }
    }
    check("1000 replacements each run the new code", ok);
    check("no slots are lost", functions_in_use() == 2);
    check("remove", runtime_stop_rule("number") == RUNTIME_OK && !find_rule("number")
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

        ok = load(src) == OK;
        fsim_init(&sim);
        ok = ok && isa_sim_call(&sim, &fn_env, as.code, as.num_words) == 0;
        for (int wait = 0; ok && wait < 100; wait++) {
            if (find_rule("sim") && info.runs > 0) {
                break;
            }
            k_msleep(1);
        }
        ok = ok && state.s[7] == 1
            && memcmp(state.s, &sim.ctx[offsetof(struct fn_ctx, s) / 4], sizeof(state.s)) == 0;
        if (!ok) {
            printk("  0x%x and 0x%x:\n", a, b);
            for (int k = 0; k < FN_NUM_STATE; k++) {
                printk("  s%d CPU 0x%x simulator 0x%x\n", k, state.s[k],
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
    check("load failing function", start(HEAD("bad") "li a0, led\nli a1, 1\ncall set_pin\n"
                                                        "fail 42\n", 20) == OK);
    k_msleep(15);
    check("failing function switched the LED on", led_is_on());
    k_msleep(200);
    check("disabled after 3 failures", find_rule("bad") && info.disabled
            && info.runs == 3 && info.fails == 3 && info.last_fail == 42);
    check("its LED is off again", !led_is_on());
    find_rule("counter");
    runs = info.runs;
    k_msleep(100);
    check("other functions keep running", find_rule("counter") && info.runs > runs);
    check("its pin can be used again", start(TOGGLE, 100) == OK);

    runtime_stop_rule("bad");
    runtime_stop_rule("counter");
    runtime_stop_rule("toggle");
}

static void test_full(void)
{
    static const char *const src[] = { COUNTER("f0"), COUNTER("f1"), COUNTER("f2"), COUNTER("f3"),
        COUNTER("f4"), COUNTER("f5"), COUNTER("f6"), COUNTER("f7") };
    static const int32_t one[FASM_MAX_ARGS] = { 1 };
    bool ok = true;

    for (size_t i = 0; i < ARRAY_SIZE(src); i++) {
        ok = ok && load(src[i]) == OK;
    }
    k_msleep(200);
    for (size_t i = 0; i < ARRAY_SIZE(src); i++) {
        ok = ok && runtime_get_rule(i, &info) && find_rule(info.name) && info.runs >= 10 && state.s[0] == (int32_t)info.runs;
    }
    check("8 functions run at the same time", ok);
    check("a 9th is refused", load(COUNTER("f8")) == FULL);
    check("replacing still works when full", load(src[3]) == OK);
    check("so does running once", run_once(src[0], one) == OK && state.s[0] == 1);

    for (size_t i = 0; i < ARRAY_SIZE(src); i++) {
        char name[] = { 'f', (char)('0' + i), '\0' };

        runtime_stop_rule(name);
    }
    check("all slots are free again", functions_in_use() == 0);
}

static void crash_on_purpose(enum stage stage, const char *name, uint32_t insn)
{
    printk("\nCrashing on purpose (%s), the board reboots...\n", name);
    k_msleep(200); /* send the buffered output */
    progress.stage = stage;
    memset(&as, 0, sizeof(as)); /* unchecked machine code */
    strcpy(as.name, name);
    as.code[0] = insn;
    as.num_words = 1;
    start_rule(10);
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
        test_results();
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

    check("nothing is loaded after a crash", functions_in_use() == 0);
    progress.stage = STAGE_START;
    printk("\n===== SELFTEST %s: %u passed, %u failed =====\n",
        progress.failed == 0 ? "PASSED" : "FAILED", progress.passed, progress.failed);
}
