/* Feeds random and mutated programs to the assembler (build with ASan/UBSan).
 *
 * Every accepted program is decoded and executed by a small interpreter that is
 * independent of the assembler and enforces the safety rules: only fields of ctx,
 * only calls of existing functions with all arguments and free pins, no jumps out of the program, no use of registers that
 * were never written, and termination: every jump back must be limited by a check in front of it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "isa.h"
#include "test_env.h"

#define CTX_BASE 0x10000000U
#define CHECK(c)                                                                                  \
    do {                                                                                          \
        if (!(c)) {                                                                               \
            printf("FAIL %s at word %u (0x%08x), seed %llu\nprogram:\n%.*s\n", #c, pc, w,         \
                seed_now, (int)src_len, src_now);                                                 \
            exit(1);                                                                              \
        }                                                                                         \
    } while (0)

static struct fasm as;
static struct fsim sim;
static unsigned long long rng_state, seed_now;
static const char *src_now;
static size_t src_len;

static uint32_t rnd(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return (uint32_t)(rng_state >> 16);
}

static int32_t sext(uint32_t v, int bits)
{
    return (int32_t)(v << (32 - bits)) >> (32 - bits);
}

/* Jumps stay in the program, and those back come after: addi s5, s5, -n; bgez s5, 8; jr s6 */
static void check_jump(uint32_t off, uint32_t pc, uint32_t w)
{
    int32_t target = (int32_t)pc + (int32_t)off / 4;

    CHECK(off % 4 == 0 && target >= 0 && target < (int32_t)as.num_words);
    if ((int32_t)off <= 0) {
        CHECK(pc >= 3 && (as.code[pc - 3] & 0xFFFFFU) == 0x000A8A93U && (as.code[pc - 3] >> 31) != 0);
        CHECK(as.code[pc - 2] == 0x000AD463U && as.code[pc - 1] == 0x000B0067U);
        CHECK(target <= (int32_t)pc - 3); /* not into the check */
    }
}

static void execute(void)
{
    uint32_t x[32], written = (1U << 0) | (31U << 18), pc = 0, w = 0, steps = 0;
    uint32_t budget = rnd() % 1000;
    uint32_t ctx[CTX_SIZE / 4 + FASM_MAX_VARS];

    for (size_t i = 0; i < CTX_SIZE / 4 + FASM_MAX_VARS; i++) {
        ctx[i] = rnd() % 4 ? rnd() % 128 : rnd();
    }
    for (int i = 0; i < 32; i++) {
        x[i] = rnd();
    }
    x[0] = 0;
    x[18] = CTX_BASE;
    x[21] = budget;

    for (;;) {
        uint32_t op, rd, f3, rs1, rs2, f7, next, res = 0;
        bool wr = false;

        CHECK(pc < as.num_words);
        /* The check must count at least as many instructions as were executed */
        CHECK(++steps <= FASM_MAX_WORDS + budget - x[21]);
        w = as.code[pc];
        op = w & 0x7F, rd = (w >> 7) & 31, f3 = (w >> 12) & 7;
        rs1 = (w >> 15) & 31, rs2 = (w >> 20) & 31, f7 = w >> 25;
        next = pc + 1;

        if (w == 0x00098067U) { /* jr s3 */
            CHECK(((written >> 10) & 1) && x[10] <= 255);
            return;
        }
        if (w == 0x000B0067U) { /* jr s6: only when the budget is used up */
            CHECK((int32_t)x[21] < 0);
            return;
        }
        if (w == 0x000A00E7U) { /* jalr s4 */
            const struct fasm_call *call;

            CHECK(as.code[pc - 1] >> 20 == x[17] && x[17] < test_env.num_calls);
            call = &test_env.calls[x[17]];
            for (int i = 0; i < call->num_args; i++) {
                CHECK((written >> (10 + i)) & 1);
            }
            if ((call->flags & FASM_CALL_USES_PIN) != 0) {
                CHECK(x[10] == 8 || x[10] == 10); /* a pin, and not busy */
                CHECK((as.gpio_used >> x[10]) & 1);
            }
            if ((call->flags & FASM_CALL_NO_RESULT) == 0) {
                x[10] = rnd();
                written |= 1U << 10;
            }
            pc = next;
            continue;
        }
        if (op == 0x33 || op == 0x63 || op == 0x23) {
            CHECK((written >> rs1) & (written >> rs2) & 1);
        }
        else if (op == 0x13 || op == 0x03) {
            CHECK((written >> rs1) & 1);
        }

        switch (op) {
        case 0x37:
            res = w & 0xFFFFF000U, wr = true;
            break;
        case 0x13: {
            int32_t i = sext(w >> 20, 12);
            uint32_t a = x[rs1];

            wr = true;
            switch (f3) {
            case 0: res = a + (uint32_t)i; break;
            case 1: CHECK(f7 == 0); res = a << rs2; break;
            case 2: res = (int32_t)a < i; break;
            case 3: res = a < (uint32_t)i; break;
            case 4: res = a ^ (uint32_t)i; break;
            case 5:
                CHECK(f7 == 0 || f7 == 0x20);
                res = f7 ? (uint32_t)((int32_t)a >> rs2) : a >> rs2;
                break;
            case 6: res = a | (uint32_t)i; break;
            default: res = a & (uint32_t)i; break;
            }
            break;
        }
        case 0x33:
            CHECK(f7 == 0 || f7 == 1 || (f7 == 0x20 && (f3 == 0 || f3 == 5)));
            CHECK(f7 != 1 || f3 == 0 || f3 >= 4);
            res = rnd(), wr = true; /* any result must be safe */
            break;
        case 0x03:
        case 0x23: {
            bool store = op == 0x23;
            uint32_t addr = x[rs1]
                + (uint32_t)(store ? sext((f7 << 5) | rd, 12) : sext(w >> 20, 12));

            CHECK(f3 == 2);
            CHECK(addr - CTX_BASE < sizeof(ctx) && addr % 4 == 0);
            CHECK(!store || addr - CTX_BASE >= CTX_IN_SIZE);
            if (addr - CTX_BASE >= CTX_SIZE) {
                uint32_t bit = 1U << ((addr - CTX_BASE - CTX_SIZE) / 4);

                CHECK(((store ? 0 : as.vars_in) | as.vars_out) & bit);
                CHECK(!store || !(test_env.vars_busy & bit));
            }
            if (store) {
                ctx[(addr - CTX_BASE) / 4] = x[rs2];
            }
            res = ctx[(addr - CTX_BASE) / 4];
            wr = !store;
            break;
        }
        case 0x63: {
            uint32_t off = ((w >> 7) & 0x1E) | ((w >> 20) & 0x7E0) | ((w << 4) & 0x800)
                | ((w >> 19) & 0x1000);
            uint32_t a = x[rs1], b = x[rs2];
            bool taken = false;

            off |= 0U - (off & 0x1000);
            check_jump(off, pc, w);
            CHECK(rs1 != 21 || (rs2 == 0 && f3 == 5 && off == 8));
            switch (f3) {
            case 0: taken = a == b; break;
            case 1: taken = a != b; break;
            case 4: taken = (int32_t)a < (int32_t)b; break;
            case 5: taken = (int32_t)a >= (int32_t)b; break;
            case 6: taken = a < b; break;
            case 7: taken = a >= b; break;
            default: CHECK(!"branch");
            }
            if (rs1 != 21 && rnd() % 2) { /* explore both sides */
                taken = !taken;
            }
            next = taken ? pc + (uint32_t)((int32_t)off / 4) : pc + 1;
            break;
        }
        case 0x6F: {
            uint32_t off = ((w >> 20) & 0x7FE) | ((w >> 9) & 0x800) | (w & 0xFF000)
                | ((w >> 11) & 0x100000);

            CHECK(rd == 0);
            off |= 0U - (off & 0x100000);
            check_jump(off, pc, w);
            next = pc + (uint32_t)((int32_t)off / 4);
            break;
        }
        default:
            CHECK(!"opcode");
        }

        if (wr) {
            CHECK(rd != 21 || (w & 0xFFFFFU) == 0x000A8A93U); /* addi s5, s5 */
            CHECK(rd == 21 || (rd >= 5 && rd <= 7) || (rd >= 10 && rd <= 17) || rd >= 28);
            x[rd] = res;
            written |= 1U << rd;
        }
        pc = next;
    }
}

static const char *const pieces[] = { "add ", "sub ", "and ", "sltu ", "div ", "addi ", "andi ",
    "slli ", "srai ", "lw ", "sw ", "beq ", "bne ", "blt ", "bgeu ", "ble ", "beqz ", "j ", "li ", "mv ", "ret",
    "fail ", "a0", "a1", "a2", "a7", "t0", "t1", "t2", "t5", "t6", "zero", "sp", ", ", ", ", ",",
    "\n", "\n", "\n", "l1", "l2", "l3", "l1:", "l2:\n", "l3:\n", ":", "0", "1", "5", "0x400",
    "0x20", "-2048", "2047", "4096", "0xFFFFFFFF", "99999999999", "ctx.temp", "ctx.s0", "ctx.s7",
    "ctx.", "call ", "pin_set", "pin_get", "four", "led", "fan", "button", "water_pump", ".func ",
    ".out ", "humidity", "light", "new", "ctx.humidity", "ctx.light", "ctx.new", " -> ", "=", "#", "\"", "(a0)", "\t", "\r\n", "\xff", "-" };

#define PICK(a) a[rnd() % (sizeof(a) / sizeof(a[0]))]

/* One of the next labels, or one that was already defined */
static int pick_label(int next)
{
    return next > 0 && rnd() % 3 == 0 ? (int)(rnd() % (uint32_t)next) : next + (int)(rnd() % 3);
}

/* Mostly valid program, so that many are accepted and executed */
static size_t generate(char *buf, size_t cap)
{
    static const char *const r[] = { "a1", "a2", "a0", "t0", "t3", "t6" };
    static const char *const rr[] = { "add", "sub", "xor", "sltu", "mul", "div", "sra", "remu" };
    static const char *const ri[] = { "addi", "andi", "xori", "slti", "sltiu", "ori" };
    static const char *const br[] = { "beq", "bne", "blt", "bge", "bltu", "bgeu", "bgt", "ble",
        "bgtu", "bleu" };
    static const char *const bz[] = { "beqz", "bnez", "bltz", "bgez", "bgtz", "blez" };
    static const char *const ld[] = { "ctx.temp", "ctx.s0", "ctx.s7", "ctx.light" };
    static const char *const st[] = { "ctx.s0", "ctx.s3", "ctx.s7" };
    bool out = rnd() % 2;
    static const char *const pin[] = { "led", "led", "fan", "8", "water_pump" };
    size_t n = 0;
    int next_label = 0, lines = (int)(rnd() % 40);

#define P(...) n += (size_t)snprintf(buf + n, cap - n, __VA_ARGS__)
    P(".func f\n%s", out ? ".out new\n" : "");
    for (int i = 0; i < 6; i++) {
        if (rnd() % 8) {
            P("li %s, %d\n", r[i], (int)(rnd() % 3 ? rnd() % 100 : rnd()));
        }
    }
    for (int i = 0; i < lines; i++) {
        switch (rnd() % 10) {
        case 0: case 1: P("%s %s, %s, %s\n", PICK(rr), PICK(r), PICK(r), PICK(r)); break;
        case 2: P("%s %s, %s, %d\n", PICK(ri), PICK(r), PICK(r), (int)(rnd() % 4096) - 2048); break;
        case 3: P("lw %s, %s\n", PICK(r), PICK(ld)); break;
        case 4: P("sw %s, %s\n", PICK(r), out && rnd() % 2 ? "ctx.new" : PICK(st)); break;
        case 5:
            if (rnd() % 4 == 0) {
                P("%s %s, l%d\n", PICK(bz), PICK(r), pick_label(next_label));
                break;
            }
            /* fall through */
        case 6:
            P("%s %s, %s, l%d\n", PICK(br), PICK(r), PICK(r), pick_label(next_label));
            break;
        case 7: P("l%d:\n", next_label++); break;
        case 8:
            switch (rnd() % 4) {
            case 0: P("call pin_get\n"); break;
            case 1: P("li a3, 1\ncall four\n"); break;
            default: P("li a0, %s\ncall pin_set\n", PICK(pin)); break;
            }
            break;
        default:
            if (rnd() % 3 == 0) {
                P(rnd() % 2 ? "ret\n" : "j l%d\n", pick_label(next_label));
            }
            break;
        }
    }
    for (int i = 0; i < 3; i++) {
        P("l%d:\n", next_label++);
    }
    P(rnd() % 2 ? "ret\n" : "fail 7\n");
    return n;
}

int main(int argc, char **argv)
{
    unsigned long long iterations = argc > 1 ? strtoull(argv[1], NULL, 0) : 100000;
    unsigned long long seed = argc > 2 ? strtoull(argv[2], NULL, 0) : 1, accepted = 0;
    static char text[8192];

    for (unsigned long long i = 0; i < iterations; i++) {
        size_t n = 0;
        char *exact;

        seed_now = (seed << 32) + i;
        rng_state = (seed_now + 1) * 0x9E3779B97F4A7C15ULL;
        rnd();

        switch (rnd() % 4) {
        case 0: /* random bytes */
            for (n = rnd() % 200; n > 0; n--) {
                text[n - 1] = (char)rnd();
            }
            n = 200;
            break;
        case 1: /* random tokens */
            n = (size_t)snprintf(text, sizeof(text), ".func f\n");
            for (uint32_t k = rnd() % 60; k > 0; k--) {
                n += (size_t)snprintf(text + n, sizeof(text) - n, "%s", PICK(pieces));
            }
            break;
        default:
            n = generate(text, sizeof(text));
            for (uint32_t k = rnd() % 4 == 0 ? rnd() % 4 : 0; k > 0; k--) {
                text[rnd() % n] = (char)(rnd() % 3 ? ' ' + rnd() % 95 : rnd());
            }
            break;
        }

        /* Exactly-sized heap copy: ASan reports any read past the end */
        exact = malloc(n ? n : 1);
        memcpy(exact, text, n);
        src_now = exact;
        src_len = n;
        if (fasm_assemble(&as, &test_env, exact, n) == FASM_OK) {
            accepted++;
            for (int k = 0; k < 8; k++) {
                execute();
            }
            fsim_init(&sim);
            sim.budget = 1000;
            if (isa_sim_call(&sim, &test_env, as.code, as.num_words) < 0) {
                printf("FAIL simulator refused a program, seed %llu:\n%.*s\n", seed_now, (int)n,
                    exact);
                return 1;
            }
        }
        else if (as.num_words != 0 || as.err_msg[0] == '\0' || strpbrk(as.err_msg, "\"\r\n")) {
            printf("FAIL bad error state, seed %llu: %s\n", seed_now, as.err_msg);
            return 1;
        }
        free(exact);
    }

    printf("fuzz seed %llu: %llu programs, %llu accepted and executed\n", seed, iterations,
        accepted);
    return accepted == 0;
}
