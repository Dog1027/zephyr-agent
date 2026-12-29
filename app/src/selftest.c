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
#include "runtime.h"
#include "isa.h"

#define STAGE_MAGIC 0x54455354U
#define LED         BIT(8)

enum stage {
    STAGE_START,
    STAGE_ILLEGAL_INSN,
    STAGE_HANG,
};

static BOARD_RETAINED struct {
    uint32_t magic;
    uint32_t stage;
    uint32_t passed;
    uint32_t failed;
} progress;

static struct fasm as;
static struct runtime_info info;

#define HEAD(name, period) ".func " name "\n.period " #period "\n"

/* Counts calls in s0, LED on when even (active low) */
#define TOGGLE(period)                                                                            \
    HEAD("toggle", period)                                                                        \
    "lw t0, ctx.s0\n"                                                                             \
    "addi t0, t0, 1\n"                                                                            \
    "sw t0, ctx.s0\n"                                                                             \
    "andi t0, t0, 1\n"                                                                            \
    "li t1, 0x100\n"                                                                              \
    "beq t0, zero, off\n"                                                                         \
    "sw t1, GPIO_OUT_W1TC\n"                                                                      \
    "ret\n"                                                                                       \
    "off:\n"                                                                                      \
    "li t1, 0x100\n"                                                                              \
    "sw t1, GPIO_OUT_W1TS\n"                                                                      \
    "ret\n"

#define COUNTER(name) HEAD(name, 10) "lw t0, ctx.s0\naddi t0, t0, 1\nsw t0, ctx.s0\nret\n"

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

static enum runtime_err load(const char *src)
{
    enum runtime_err err = runtime_load(src, strlen(src), &as);

    if (err == RUNTIME_E_ASM) {
        printk("  line %u %s: %s\n", as.err_line, fasm_err_name(as.err), as.err_msg);
    }
    return err;
}

static bool rejected(const char *src, enum fasm_err err, unsigned int line)
{
    return load(src) == RUNTIME_E_ASM && as.err == err && as.err_line == line;
}

static bool led_is_high(void)
{
    return (board_gpio_read() & LED) != 0;
}

static void test_once(void)
{
    static const char src[] = ".func once\nlw t0, ctx.s0\naddi t0, t0, 5\nsw t0, ctx.s0\nli t1, 0x100\n"
                              "sw t1, GPIO_OUT_W1TC\nret\n";
    enum runtime_err err = runtime_run_once(src, strlen(src), &as, &info);

    check("run once", err == RUNTIME_OK && info.runs == 1 && info.s[0] == 5 && !led_is_high());
    check("nothing of it stays", runtime_slots_used() == 0 && !runtime_find("once", &info));
    board_gpio_safe(LED);
}

static void test_run(void)
{
    int changes = 0;
    int64_t end;
    bool last;

    check("LED is off at first", led_is_high());
    check("load", load(TOGGLE(100)) == RUNTIME_OK);

    last = led_is_high();
    end = k_uptime_get() + 1000;
    while (k_uptime_get() < end) {
        k_msleep(5);
        if (led_is_high() != last) {
            last = !last;
            changes++;
        }
    }
    printk("  LED changed %d times in 1 s\n", changes);
    check("LED toggles every 100 ms", changes >= 8 && changes <= 12);
    check("state is kept between calls",
        runtime_find("toggle", &info) && info.s[0] == (int32_t)info.runs && info.runs >= 8);
}

static void test_reject(void)
{
    uint32_t runs;

    runtime_find("toggle", &info);
    runs = info.runs;
    check("pin of another function is rejected",
        rejected(HEAD("other", 10) "li t0, 0x100\nsw t0, GPIO_OUT_W1TS\nret\n", FASM_E_GPIO_BUSY,
            4));
    check("other pins are rejected",
        rejected(HEAD("other", 10) "li t0, 0x400\nsw t0, GPIO_OUT_W1TS\nret\n", FASM_E_REG_MASK,
            4));
    check("a bad new version is rejected",
        rejected(HEAD("toggle", 10) "again:\nj again\n", FASM_E_BACKWARD, 4));
    k_msleep(300);
    check("the old version keeps running",
        runtime_find("toggle", &info) && info.runs > runs && info.period_ms == 100);
}

static void test_replace(void)
{
    bool ok = true;
    char src[128];

    check("replace", load(TOGGLE(20)) == RUNTIME_OK && runtime_find("toggle", &info)
            && info.period_ms == 20 && info.runs < 5 && runtime_slots_used() == 1);

    /* Every version stores its own number, so a stale one would be noticed */
    for (int i = 1; ok && i <= 1000; i++) {
        snprintf(src, sizeof(src), HEAD("number", 10) "li t0, %d\nsw t0, ctx.s0\nret\n", i * 4097);
        ok = load(src) == RUNTIME_OK;
        for (int wait = 0; ok && wait < 100; wait++) {
            if (runtime_find("number", &info) && info.runs > 0) {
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
    check("no slots are lost", runtime_slots_used() == 2);
    check("remove", runtime_remove("number") == RUNTIME_OK && !runtime_find("number", &info)
            && runtime_remove("number") == RUNTIME_E_NOT_FOUND);
}

/* The simulator used to judge programs of LLMs must calculate exactly like the CPU */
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
        int n = snprintf(src, sizeof(src), HEAD("sim", 10) "li t0, 0x%x\nli t1, 0x%x\nli t2, 0\n"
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
        fsim_init(&sim, &names_env);
        ok = ok && isa_sim_call(&sim, &names_env, as.code, as.num_words) == 0;
        for (int wait = 0; ok && wait < 100; wait++) {
            if (runtime_find("sim", &info) && info.runs > 0) {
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
    runtime_remove("sim");
    check("simulator calculates like the CPU (144 value pairs)", ok);
}

static void test_fail(void)
{
    uint32_t runs;

    /* Takes over the LED, switches it on and then fails */
    runtime_remove("toggle");
    check("remove sets the safe level", led_is_high());
    load(COUNTER("counter"));
    check("load failing function", load(HEAD("bad", 20) "li t0, 0x100\nsw t0, GPIO_OUT_W1TC\n"
                                                        "fail 42\n") == RUNTIME_OK);
    k_msleep(15);
    check("failing function switched the LED on", !led_is_high());
    k_msleep(200);
    check("disabled after 3 failures", runtime_find("bad", &info) && info.disabled
            && info.runs == 3 && info.fails == 3 && info.last_fail == 42);
    check("its LED is off again", led_is_high());
    runtime_find("counter", &info);
    runs = info.runs;
    k_msleep(100);
    check("other functions keep running", runtime_find("counter", &info) && info.runs > runs);
    check("its pin can be used again", load(TOGGLE(100)) == RUNTIME_OK);

    runtime_remove("bad");
    runtime_remove("counter");
    runtime_remove("toggle");
}

static void test_full(void)
{
    static const char *const src[] = { COUNTER("f0"), COUNTER("f1"), COUNTER("f2"), COUNTER("f3"),
        COUNTER("f4"), COUNTER("f5"), COUNTER("f6"), COUNTER("f7") };
    bool ok = true;

    for (size_t i = 0; i < ARRAY_SIZE(src); i++) {
        ok = ok && load(src[i]) == RUNTIME_OK;
    }
    k_msleep(200);
    for (size_t i = 0; i < ARRAY_SIZE(src); i++) {
        ok = ok && runtime_get(i, &info) && info.runs >= 10 && info.s[0] == (int32_t)info.runs;
    }
    check("8 functions run at the same time", ok);
    check("a 9th is refused", load(COUNTER("f8")) == RUNTIME_E_FULL);
    check("replacing still works when full", load(src[3]) == RUNTIME_OK);

    for (size_t i = 0; i < ARRAY_SIZE(src); i++) {
        char name[] = { 'f', (char)('0' + i), '\0' };

        runtime_remove(name);
    }
    check("all slots are free again", runtime_slots_used() == 0);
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
        test_run();
        test_reject();
        test_replace();
        test_simulator();
        test_fail();
        test_full();
        if (!IS_ENABLED(CONFIG_SOC_SERIES_ESP32C3)) {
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

    check("nothing is loaded after a crash", runtime_slots_used() == 0);
    progress.stage = STAGE_START;
    printk("\n===== SELFTEST %s: %u passed, %u failed =====\n",
        progress.failed == 0 ? "PASSED" : "FAILED", progress.passed, progress.failed);
}
