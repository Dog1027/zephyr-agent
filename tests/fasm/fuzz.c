/* Feeds random and mutated programs to the assembler (build with ASan/UBSan).
 *
 * Every accepted program is decoded and executed by a small interpreter that is
 * independent of the assembler and enforces the safety rules: only whitelisted
 * addresses, no jumps backwards or out of the program, no use of registers that
 * were never written, and termination.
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

static void execute(void)
{
    uint32_t x[32], written = (1U << 0) | (1U << 1) | (1U << 10), pc = 0, w = 0, steps = 0;
    uint32_t ctx[CTX_SIZE / 4];

    for (size_t i = 0; i < CTX_SIZE / 4; i++) {
        ctx[i] = rnd() % 4 ? rnd() % 128 : rnd();
    }
    for (int i = 0; i < 32; i++) {
        x[i] = rnd();
    }
    x[0] = 0;
    x[10] = CTX_BASE;

    for (;;) {
        uint32_t op, rd, f3, rs1, rs2, f7, next, res = 0;
        bool wr = false;

        CHECK(pc < as.num_words);
        CHECK(++steps <= FASM_MAX_WORDS);
        w = as.code[pc];
        op = w & 0x7F, rd = (w >> 7) & 31, f3 = (w >> 12) & 7;
        rs1 = (w >> 15) & 31, rs2 = (w >> 20) & 31, f7 = w >> 25;
        next = pc + 1;

        if (w == 0x00008067U) {
            CHECK(x[10] <= 255);
            return;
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
            if (addr - CTX_BASE < CTX_SIZE) {
                uint32_t off = addr - CTX_BASE;

                CHECK(off % 4 == 0 && (!store || off >= CTX_IN_SIZE));
                if (store) {
                    ctx[off / 4] = x[rs2];
                }
                res = ctx[off / 4];
            }
            else if (store) {
                CHECK(addr == 0x60004008 || addr == 0x6000400C || addr == 0x60004FFC);
                if (addr != 0x60004FFC) {
                    CHECK((x[rs2] & ~0x7DFU) == 0); /* writable and not busy */
                    CHECK((x[rs2] & ~as.gpio_used) == 0);
                }
            }
            else {
                CHECK(addr == 0x6000403C || addr == 0x60004FFC);
                res = rnd();
            }
            wr = !store;
            break;
        }
        case 0x63: {
            uint32_t off = ((w >> 7) & 0x1E) | ((w >> 20) & 0x7E0) | ((w << 4) & 0x800)
                | ((w >> 19) & 0x1000);
            uint32_t a = x[rs1], b = x[rs2];
            bool taken = false;

            CHECK(off % 4 == 0 && off > 0 && off < FASM_MAX_WORDS * 4);
            switch (f3) {
            case 0: taken = a == b; break;
            case 1: taken = a != b; break;
            case 4: taken = (int32_t)a < (int32_t)b; break;
            case 5: taken = (int32_t)a >= (int32_t)b; break;
            case 6: taken = a < b; break;
            case 7: taken = a >= b; break;
            default: CHECK(!"branch");
            }
            if (rnd() % 2) { /* explore both sides */
                taken = !taken;
            }
            next = taken ? pc + off / 4 : pc + 1;
            break;
        }
        case 0x6F: {
            uint32_t off = ((w >> 20) & 0x7FE) | ((w >> 9) & 0x800) | (w & 0xFF000)
                | ((w >> 11) & 0x100000);

            CHECK(rd == 0 && off % 4 == 0 && off > 0 && off < FASM_MAX_WORDS * 4);
            next = pc + off / 4;
            break;
        }
        default:
            CHECK(!"opcode");
        }

        if (wr) {
            /* a0 may only change right before ret */
            CHECK((rd >= 5 && rd <= 7) || (rd >= 11 && rd <= 17) || rd >= 28
                || (rd == 10 && pc + 1 < as.num_words && as.code[pc + 1] == 0x00008067U));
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
    "ctx.", "GPIO_OUT_W1TS", "GPIO_OUT_W1TC", "GPIO_IN", "TEST_HI", ".func ", ".period ",
    " -> ", "=", "#", "\"", "(a0)", "\t", "\r\n", "\xff", "-" };

#define PICK(a) a[rnd() % (sizeof(a) / sizeof(a[0]))]

/* Mostly valid program, so that many are accepted and executed */
static size_t generate(char *buf, size_t cap)
{
    static const char *const r[] = { "a1", "a2", "a6", "t0", "t3", "t6" };
    static const char *const rr[] = { "add", "sub", "xor", "sltu", "mul", "div", "sra", "remu" };
    static const char *const ri[] = { "addi", "andi", "xori", "slti", "sltiu", "ori" };
    static const char *const br[] = { "beq", "bne", "blt", "bge", "bltu", "bgeu", "bgt", "ble",
        "bgtu", "bleu" };
    static const char *const bz[] = { "beqz", "bnez", "bltz", "bgez", "bgtz", "blez" };
    static const char *const ld[] = { "ctx.temp", "ctx.s0", "ctx.s7", "GPIO_IN", "TEST_HI" };
    static const char *const st[] = { "ctx.s0", "ctx.s3", "ctx.s7", "TEST_HI" };
    static const char *const hw[] = { "GPIO_OUT_W1TS", "GPIO_OUT_W1TC" };
    size_t n = 0;
    int next_label = 0, lines = (int)(rnd() % 40);

#define P(...) n += (size_t)snprintf(buf + n, cap - n, __VA_ARGS__)
    P(".func f\n.period 10\n");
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
        case 4: P("sw %s, %s\n", PICK(r), PICK(st)); break;
        case 5:
            if (rnd() % 4 == 0) {
                P("%s %s, l%d\n", PICK(bz), PICK(r), next_label + (int)(rnd() % 3));
                break;
            }
            /* fall through */
        case 6:
            P("%s %s, %s, l%d\n", PICK(br), PICK(r), PICK(r), next_label + (int)(rnd() % 3));
            break;
        case 7: P("l%d:\n", next_label++); break;
        case 8: P("li t3, %u\nsw t3, %s\n", 1U << (rnd() % 12), PICK(hw)); break;
        default:
            if (rnd() % 3 == 0) {
                P(rnd() % 2 ? "ret\n" : "j l%d\n", next_label);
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
            n = (size_t)snprintf(text, sizeof(text), ".func f\n.period 10\n");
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
            fsim_init(&sim, &test_env);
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
