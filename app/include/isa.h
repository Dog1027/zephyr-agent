/* Everything that depends on the instruction set of the CPU.
 *
 * To support another one, implement this in src/isa/<name>/ and select it in
 * CMakeLists.txt; nothing else in the firmware knows the instruction set. Programs
 * consist of 32-bit words, and jumps only go forward. All files except cpu.c are plain
 * C, for the host tests.
 */
#ifndef ISA_H
#define ISA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fasm_internal.h"
#include "fsim.h"

/* --- Assembler: asm.c --- */

/* Bit mask of CPU registers that always read 0 */
extern const uint32_t isa_zero_regs;

/* Reads the operands of instruction t, checks them and emits the code. A function
 * returns 0 or the number of "fail". It is called with isa_call().
 */
bool isa_instruction(struct fasm *as, struct fasm_token t);

/* Sets the distance in bytes of a jump emitted by fasm_jump() */
void isa_patch_jump(uint32_t *word, uint32_t distance);

/* --- Simulator: sim.c, only for tests --- */

/* Calls the function once, with ctx at address 0. Returns its result, or -1 if the code
 * does something the assembler should have refused.
 */
int32_t isa_sim_call(struct fsim *sim, const struct fasm_env *env, const uint32_t *code,
    size_t num_words);

/* --- Programs and texts: text.c --- */

/* For the LLM: registers, instructions and memory access */
extern const char isa_manual[];
/* For the LLM: "Example ...:" and a program */
extern const char isa_example[];

/* A pin controlled by a rule */
struct isa_rule {
    const char *name;
    int period_ms;
    const char *pin;
    /* Not for isa_write_blink() */
    const char *input; /* ctx field */
    bool above; /* on if input > on_value, off if < off_value; otherwise the reverse */
    int on_value;
    int off_value;
};

/* Write the source of the rule */
void isa_write_threshold(char *buf, size_t cap, const struct isa_rule *rule);
void isa_write_blink(char *buf, size_t cap, const struct isa_rule *rule);
/* Calls notify when input > on_value (or <), and again only after this was not the case for
 * pause periods
 */
void isa_write_notify(char *buf, size_t cap, const struct isa_rule *rule, int pause);
/* Calls a function of calls.h with num_args numbers and provides the result as the shared value */
void isa_write_input(char *buf, size_t cap, const struct isa_rule *rule, const char *call, const int32_t *args,
    size_t num_args);

/* --- CPU: cpu.c, not in the host tests --- */

struct arch_esf;

/* Calls an assembled function. While it runs, it can use calls_dispatch() of calls.h. */
int32_t isa_call(uintptr_t code, void *ctx);

/* Makes code that was just written visible to instruction fetches */
void isa_sync_code(void);

/* Where and why the CPU stopped. esf may be NULL. */
void isa_fault_info(const struct arch_esf *esf, uint32_t *pc, uint32_t *cause);

#endif
