/* Depends on the CPU as well, but not on functions: src/isa/<name>/fault.c */
#ifndef FAULT_H
#define FAULT_H

#include <stdint.h>

struct arch_esf;

/* Where and why the CPU stopped. esf may be NULL. */
void fault_info(const struct arch_esf *esf, uint32_t *pc, uint32_t *cause);

#endif
