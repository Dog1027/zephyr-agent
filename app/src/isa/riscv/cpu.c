#include <zephyr/arch/cpu.h>

#include "isa.h"

void isa_sync_code(void)
{
    __asm__ volatile("fence.i" ::: "memory");
}

void isa_fault_info(const struct arch_esf *esf, uint32_t *pc, uint32_t *cause)
{
    *pc = esf != NULL ? (uint32_t)esf->mepc : 0;
    *cause = (uint32_t)csr_read(mcause);
}
