/* RISC-V assembly for the LLM and for the rules */
#include <stdio.h>

#include "function/isa.h"

const char isa_load_arg[] = "li a0, ";
const char isa_return[] = "ret";
const char isa_ends[] = "ret, fail or j";

const char *isa_arg_name(size_t i)
{
    static const char *const names[FASM_MAX_ARGS] = { "a0", "a1", "a2", "a3", "a4", "a5", "a6" };

    return names[i];
}

const char isa_manual[] =
    "Standard RISC-V assembly, a subset of RV32IM, one instruction per line, # for comments.\n"
    "The numbers for the function are in a0, a1, ... at first. The result is what is in a0 at ret.\n"
    "Registers: only a0-a6, t0-t6 and zero (read only); there is no t7. Reuse registers that are "
    "no longer needed. Every other register must be written before it is read; values are lost when the "
    "function ends.\n"
    "Memory only by name: lw t0, ctx.PIN (1 if on) / lw t0, ctx.time_ms / lw or sw t0, ctx.s0 to ctx.s7 "
    "(0 at first" RULES_TEXT("; kept from run to run in a rule") ").\n"
    "add sub and or xor sll srl sra slt sltu mul div divu rem remu rd, rs1, rs2 - only registers, so to divide by 58: "
    "li t1, 58, then div a0, a0, t1\n"
    "addi andi ori xori slti sltiu rd, rs1, imm (-2048 to 2047) / slli srli srai rd, rs1, 0-31\n"
    "beq bne blt bge bgt ble bltu bgeu rs1, rs2, label (bgt a, b, x jumps to x if a > b) / "
    "beqz bnez rs, label / j label / li rd, number or pin / mv rd, rs / ret / "
    "fail N (1-255, ends it with an error)\n"
    "Jumps back make a loop. One run may take 100 ms in all, then it is stopped. There are no other "
    "instructions. The last instruction must be ret, fail or j. At most 128 instructions.\n"
    "call NAME uses a function of the firmware, with its arguments in a0, a1, ... For example set_pin(pin, on): li a0, led, "
    "then li a1, 1, then call set_pin. What it returns is in a0, all other registers keep their values. The functions:\n";

const char isa_example[] =
    "Start every label with a comment that says when it is taken, as in these examples. "
    "Sending: function call send_pulses 20 sends 20 short pulses on a pin called led:\n"
    ".func send_pulses\n"
    "mv t0, a0         # the number after the name\n"
    "again:            # once per pulse\n"
    "li a0, led\n"
    "li a1, 1\n"
    "li a2, 500\n"
    "call send_pulse_us\n"
    "li a0, 500\n"
    "call wait_us\n"
    "addi t0, t0, -1\n"
    "bgtz t0, again\n"
    "ret\n"
    "\nMeasuring: the speed of a fan with a signal on a pin called tacho, 2 pulses per turn:\n"
    ".func measure_fan_rpm\n"
    "li a0, tacho\n"
    "li a1, 1\n"
    "li a2, 40000      # wait 40 ms at most\n"
    "call measure_pulse_us\n"
    "bltz a0, bad      # -1 if there was no pulse\n"
    "mv t0, a0         # t0 = how long the pulse was in us\n"
    "# on and off are equally long, 2 pulses per turn: one turn is t0 * 4\n"
    "li t1, 4\n"
    "mul t0, t0, t1\n"
    "li t1, 60000000   # us per minute\n"
    "div a0, t1, t0    # the result: a0 = t1 / t0\n"
    "ret\n"
    "bad:              # no pulse: no result\n"
    "fail 1\n"
    RULES_TEXT("Then: rule create slow when measure_fan_rpm -lt 500 do pin led on else pin led off\n");

void isa_write_call(char *buf, size_t cap, const char *name, size_t num_args)
{
    size_t n = (size_t)snprintf(buf, cap, ".func %s\n", name);

    for (size_t i = 0; i < num_args; i++) {
        n += (size_t)snprintf(buf + n, cap - n, "mv a%u, a%u\n", (unsigned int)i, (unsigned int)i);
    }
    snprintf(buf + n, cap - n, "call %s\nli t0, -1\nbeq a0, t0, bad\nret\nbad:\nfail 1\n", name);
}
