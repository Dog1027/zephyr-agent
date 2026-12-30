/* RISC-V assembly for the LLM and for the rules */
#include <stdio.h>

#include "isa.h"

const char isa_manual[] =
    "RISC-V subset, one instruction per line, # for comments.\n"
    "Registers: only a0-a6, t0-t6 and zero (read only); there is no t7. Reuse registers that are "
    "no longer needed. Every register must be written before it is read; values are lost when the "
    "function ends.\n"
    "Memory only by name: lw t0, ctx.temp / lw t0, ctx.time_ms / lw or sw t0, ctx.s0 to ctx.s7 "
    "(0 at first; kept from run to run in a rule).\n"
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
    "for a pin called led. In a rule with every 1 do call hot5, it switches the pin on after temp was "
    "above 50 for 5 seconds, otherwise off:\n"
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

void isa_write_call(char *buf, size_t cap, const char *name, const char *out, const char *function,
    const int32_t *args, size_t num_args)
{
    size_t n = (size_t)snprintf(buf, cap, ".func %s\n", name);

    if (out != NULL) {
        n += (size_t)snprintf(buf + n, cap - n, ".out %s\n", out);
    }
    for (size_t i = 0; i < num_args; i++) {
        n += (size_t)snprintf(buf + n, cap - n, "li a%u, %d\n", (unsigned int)i, (int)args[i]);
    }
    n += (size_t)snprintf(buf + n, cap - n, "call %s\nli t0, -1\nbeq a0, t0, bad\n", function);
    if (out != NULL) {
        n += (size_t)snprintf(buf + n, cap - n, "sw a0, ctx.%s\n", out);
    }
    snprintf(buf + n, cap - n, "ret\nbad:\nfail 1\n");
}
