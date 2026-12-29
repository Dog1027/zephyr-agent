/* RISC-V assembly for the LLM and for the rules */
#include <stdio.h>

#include "isa.h"

const char isa_manual[] =
    "RISC-V subset, one instruction per line, # for comments.\n"
    "Registers: only a1-a6, t0-t6 and zero (read only); there is no t7. Reuse registers that are "
    "no longer needed. Every register must be written before it is read; values are lost between "
    "calls.\n"
    "Memory only by name: lw t0, ctx.temp / lw t0, ctx.time_ms / lw or sw t0, ctx.s0 to ctx.s7 "
    "(kept between calls, 0 at first) / sw t0, GPIO_OUT_W1TS or GPIO_OUT_W1TC / lw t0, GPIO_IN.\n"
    "add sub and or xor sll srl sra slt sltu mul div divu rem remu rd, rs1, rs2\n"
    "addi andi ori xori slti sltiu rd, rs1, imm (-2048 to 2047) / slli srli srai rd, rs1, 0-31\n"
    "beq bne blt bge bgt ble bltu bgeu rs1, rs2, label (bgt a, b, x jumps to x if a > b) / "
    "beqz bnez rs, label / j label / li rd, number / mv rd, rs / ret / "
    "fail N (1-255, reports an error; 3 in a row stop the function)\n"
    "Jumps only go forward: no loops, no calls, no other instructions. The last instruction must "
    "be ret, fail or j. At most 128 instructions.\n"
    "A value written to GPIO_OUT_* must be set with li in the same block, after the last label.\n";

const char isa_example[] =
    "Start every branch and label with a comment that says when it is taken, as in this example "
    "for a pin called led with bit value 0x100, on = GPIO_OUT_W1TC. On after temp was above 50 for "
    "5 calls in a row, otherwise off:\n"
    ".func hot5\n"
    ".period 1000\n"
    "# s0 = calls in a row with temp > 50\n"
    "lw t0, ctx.temp\n"
    "li t1, 50\n"
    "bgt t0, t1, hot   # if temp > 50\n"
    "# temp <= 50: start again, off\n"
    "sw zero, ctx.s0\n"
    "li t2, 0x100\n"
    "sw t2, GPIO_OUT_W1TS\n"
    "ret\n"
    "hot:              # temp > 50: count\n"
    "lw t3, ctx.s0\n"
    "addi t3, t3, 1\n"
    "sw t3, ctx.s0\n"
    "li t4, 5\n"
    "blt t3, t4, wait  # if count < 5\n"
    "# count >= 5: on\n"
    "li t2, 0x100\n"
    "sw t2, GPIO_OUT_W1TC\n"
    "wait:\n"
    "ret\n";

void isa_write_threshold(char *buf, size_t cap, const struct isa_rule *rule)
{
    const char *on = rule->above ? "bgt" : "blt";
    const char *off = rule->above ? "blt" : "bgt";

    snprintf(buf, cap,
        ".func %s\n.period %d\n"
        "lw t0, ctx.%s\nli t1, %d\nli t2, %d\n"
        "%s t0, t1, on\n%s t0, t2, off\nret\n"
        "on:\nli t3, 0x%x\nsw t3, %s\nret\n"
        "off:\nli t3, 0x%x\nsw t3, %s\nret\n",
        rule->name, rule->period_ms, rule->input, rule->on_value, rule->off_value, on, off,
        (unsigned int)rule->mask, rule->on_reg, (unsigned int)rule->mask, rule->off_reg);
}

void isa_write_blink(char *buf, size_t cap, const struct isa_rule *rule)
{
    snprintf(buf, cap,
        ".func %s\n.period %d\n"
        "lw t0, ctx.s0\nxori t0, t0, 1\nsw t0, ctx.s0\n"
        "li t1, 0x%x\nbeqz t0, off\nsw t1, %s\nret\n"
        "off:\nli t1, 0x%x\nsw t1, %s\nret\n",
        rule->name, rule->period_ms, (unsigned int)rule->mask, rule->on_reg,
        (unsigned int)rule->mask, rule->off_reg);
}
