/* RISC-V assembly for the LLM and for the rules */
#include <stdio.h>

#include "isa.h"

const char isa_manual[] =
    "RISC-V subset, one instruction per line, # for comments.\n"
    "Registers: only a0-a6, t0-t6 and zero (read only); there is no t7. Reuse registers that are "
    "no longer needed. Every register must be written before it is read; values are lost when the "
    "program ends.\n"
    "Memory only by name: lw t0, ctx.temp / lw t0, ctx.time_ms / lw or sw t0, ctx.s0 to ctx.s7 "
    "(0 at first; kept from run to run if it was started with start).\n"
    "add sub and or xor sll srl sra slt sltu mul div divu rem remu rd, rs1, rs2\n"
    "addi andi ori xori slti sltiu rd, rs1, imm (-2048 to 2047) / slli srli srai rd, rs1, 0-31\n"
    "beq bne blt bge bgt ble bltu bgeu rs1, rs2, label (bgt a, b, x jumps to x if a > b) / "
    "beqz bnez rs, label / j label / li rd, number or pin / mv rd, rs / ret / "
    "fail N (1-255, reports an error; 3 in a row stop the function)\n"
    "Jumps back make a loop. One run may take 100 ms in all, then it is stopped. There are no other "
    "instructions. The last instruction must be ret, fail or j. At most 128 instructions.\n"
    "call NAME uses a function of the firmware. Arguments are in a0, a1, ..., the result is in a0; "
    "all other registers keep their values. The functions:\n";

const char isa_example[] =
    "Start every branch and label with a comment that says when it is taken, as in this example "
    "for a pin called led. Started with start hot5 1000, it switches the pin on after temp was above "
    "50 for 5 seconds, otherwise off:\n"
    ".func hot5\n"
    "# s0 = runs in a row with temp > 50\n"
    "lw t0, ctx.temp\n"
    "li t1, 50\n"
    "bgt t0, t1, hot   # if temp > 50\n"
    "# temp <= 50: start again, off\n"
    "sw zero, ctx.s0\n"
    "li a0, led\n"
    "li a1, 0\n"
    "call pin_set\n"
    "ret\n"
    "hot:              # temp > 50: count\n"
    "lw t3, ctx.s0\n"
    "addi t3, t3, 1\n"
    "sw t3, ctx.s0\n"
    "li t4, 5\n"
    "blt t3, t4, wait  # if count < 5\n"
    "# count >= 5: on\n"
    "li a0, led\n"
    "li a1, 1\n"
    "call pin_set\n"
    "wait:\n"
    "ret\n"
    "\nA loop, 20 short pulses on this pin:\n"
    ".func pulses\n"
    "li t0, 20\n"
    "again:\n"
    "li a0, led\n"
    "li a1, 1\n"
    "call pin_set\n"
    "li a0, 500\n"
    "call delay_us\n"
    "li a0, led\n"
    "li a1, 0\n"
    "call pin_set\n"
    "li a0, 500\n"
    "call delay_us\n"
    "addi t0, t0, -1\n"
    "bnez t0, again\n"
    "ret\n";

void isa_write_threshold(char *buf, size_t cap, const struct isa_rule *rule)
{
    const char *on = rule->above ? "bgt" : "blt";
    const char *off = rule->above ? "blt" : "bgt";

    snprintf(buf, cap,
        ".func %s\n"
        "lw t0, ctx.%s\nli t1, %d\nli t2, %d\n"
        "%s t0, t1, on\n%s t0, t2, off\nret\n"
        "on:\nli a0, %s\nli a1, 1\ncall pin_set\nret\n"
        "off:\nli a0, %s\nli a1, 0\ncall pin_set\nret\n",
        rule->name, rule->input, rule->on_value, rule->off_value, on, off,
        rule->pin, rule->pin);
}

void isa_write_blink(char *buf, size_t cap, const struct isa_rule *rule)
{
    snprintf(buf, cap,
        ".func %s\n"
        "lw t0, ctx.s0\nxori t0, t0, 1\nsw t0, ctx.s0\n"
        "li a0, %s\nmv a1, t0\ncall pin_set\nret\n",
        rule->name, rule->pin);
}

void isa_write_notify(char *buf, size_t cap, const struct isa_rule *rule, int pause)
{
    snprintf(buf, cap,
        ".func %s\n"
        "lw a0, ctx.%s\nli t0, %d\nlw t1, ctx.s0\n"
        "%s a0, t0, hit\n"
        "beqz t1, idle\naddi t1, t1, -1\nsw t1, ctx.s0\n"
        "idle:\nret\n"
        "hit:\nli t2, %d\nsw t2, ctx.s0\nbnez t1, known\ncall notify\n"
        "known:\nret\n",
        rule->name, rule->input, rule->on_value, rule->above ? "bgt" : "blt", pause);
}

void isa_write_input(char *buf, size_t cap, const struct isa_rule *rule, const char *call, const int32_t *args,
    size_t num_args)
{
    size_t n = (size_t)snprintf(buf, cap, ".func %s\n.out %s\n", rule->name, rule->input);

    for (size_t i = 0; i < num_args; i++) {
        n += (size_t)snprintf(buf + n, cap - n, "li a%u, %d\n", (unsigned int)i, (int)args[i]);
    }
    snprintf(buf + n, cap - n, "call %s\nli t0, -1\nbeq a0, t0, bad\nsw a0, ctx.%s\nret\nbad:\nfail 1\n", call,
        rule->input);
}
