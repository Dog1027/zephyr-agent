#include <zephyr/arch/cpu.h>
#include <zephyr/sys/util.h>

#include "builtins.h"
#include "isa.h"

/* Functions use these registers, see asm.c:
 *   s2  ctx
 *   s3  where to return to
 *   s4  isa_service, called with the index of a function in a7
 *   s5  budget for loops, negative when it is used up
 *   s6  where to go then
 */
int32_t isa_call(uintptr_t code, void *ctx, const int32_t args[FASM_MAX_ARGS], int32_t *result)
{
    register int32_t a0 __asm__("a0");
    register int32_t status __asm__("a7");

    __asm__ volatile("mv s2, %[ctx]\n"
                     "mv t0, %[code]\n"
                     "mv t1, %[args]\n"
                     "la s3, 1f\n"
                     "la s4, isa_service\n"
                     "li s5, " STRINGIFY(ISA_BUDGET) "\n"
                     "la s6, 2f\n"
                     "lw a0, 0(t1)\n"
                     "lw a1, 4(t1)\n"
                     "lw a2, 8(t1)\n"
                     "lw a3, 12(t1)\n"
                     "lw a4, 16(t1)\n"
                     "lw a5, 20(t1)\n"
                     "lw a6, 24(t1)\n"
                     "jr t0\n"
                     "2:\n"
                     "li a7, " STRINGIFY(ISA_TIMEOUT) "\n"
                     "1:\n"
                     : "=r"(a0), "=r"(status)
                     : [code] "r"(code), [ctx] "r"(ctx), [args] "r"(args)
                     : "ra", "t0", "t1", "t2", "t3", "t4", "t5", "t6", "a1", "a2", "a3", "a4", "a5",
                     "a6", "s2", "s3", "s4", "s5", "s6", "memory");
    *result = a0;
    return status;
}

/* The result, and in the upper half whether the function must end */
uint64_t isa_dispatch(int32_t a0, int32_t a1, int32_t a2, int32_t a3, int32_t a4, int32_t a5, int32_t a6,
    uint32_t index);

uint64_t isa_dispatch(int32_t a0, int32_t a1, int32_t a2, int32_t a3, int32_t a4, int32_t a5, int32_t a6,
    uint32_t index)
{
    uint32_t result = (uint32_t)builtins_dispatch(a0, a1, a2, a3, a4, a5, a6, index);

    return ((uint64_t)builtins_time_is_up() << 32) | result;
}

/* For the function, a call only changes a0: easier to write than the usual convention, where
 * most registers are lost.
 */
__asm__(".text\n"
        ".align 2\n"
        ".globl isa_service\n"
        "isa_service:\n"
        "addi sp, sp, -64\n"
        "sw ra, 0(sp)\n"
        "sw t0, 4(sp)\n"
        "sw t1, 8(sp)\n"
        "sw t2, 12(sp)\n"
        "sw t3, 16(sp)\n"
        "sw t4, 20(sp)\n"
        "sw t5, 24(sp)\n"
        "sw t6, 28(sp)\n"
        "sw a1, 32(sp)\n"
        "sw a2, 36(sp)\n"
        "sw a3, 40(sp)\n"
        "sw a4, 44(sp)\n"
        "sw a5, 48(sp)\n"
        "sw a6, 52(sp)\n"
        "call isa_dispatch\n"
        "beqz a1, 1f\n"
        "li s5, -1\n"
        "1:\n"
        "lw ra, 0(sp)\n"
        "lw t0, 4(sp)\n"
        "lw t1, 8(sp)\n"
        "lw t2, 12(sp)\n"
        "lw t3, 16(sp)\n"
        "lw t4, 20(sp)\n"
        "lw t5, 24(sp)\n"
        "lw t6, 28(sp)\n"
        "lw a1, 32(sp)\n"
        "lw a2, 36(sp)\n"
        "lw a3, 40(sp)\n"
        "lw a4, 44(sp)\n"
        "lw a5, 48(sp)\n"
        "lw a6, 52(sp)\n"
        "addi sp, sp, 64\n"
        "ret\n");

void isa_sync_code(void)
{
    __asm__ volatile("fence.i" ::: "memory");
}

void isa_fault_info(const struct arch_esf *esf, uint32_t *pc, uint32_t *cause)
{
    *pc = esf != NULL ? (uint32_t)esf->mepc : 0;
    *cause = (uint32_t)csr_read(mcause);
}
