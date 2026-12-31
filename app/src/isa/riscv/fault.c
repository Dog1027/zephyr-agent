#include "fault.h"

#include <zephyr/arch/cpu.h>

void fault_info(const struct arch_esf *esf, uint32_t *pc, uint32_t *cause)
{
    *pc = esf != NULL ? (uint32_t)esf->mepc : 0;
    *cause = (uint32_t)csr_read(mcause);
}
