/* Everything that depends on the instruction set of the CPU.
 *
 * To support another one, implement this in src/isa/<name>/ and select it in
 * CMakeLists.txt; nothing else in the firmware knows the instruction set. Functions
 * consist of 32-bit words. All files except cpu.c are plain C, for the host tests.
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
 * has a result, the first argument register at ret, and a status: 0, the number of "fail" or
 * ISA_TIMEOUT. It is called with isa_call().
 */
bool isa_instruction(struct fasm *as, struct fasm_token t);

/* Sets the distance in bytes of a jump emitted by fasm_jump(), negative for a loop */
void isa_patch_jump(uint32_t *word, int32_t distance);

/* Every function ends: before each jump back, this code subtracts the cost of the loop from what is
 * left of ISA_BUDGET, and if that is used up, makes the function return ISA_TIMEOUT. The cost of an
 * instruction is about its time: the budget is roughly 100 ms on a chip with 160 MHz.
 */
#define ISA_BUDGET  8000000
#define ISA_TIMEOUT 256
bool isa_emit_loop_check(struct fasm *as, uint32_t cost);
uint32_t isa_cost(uint32_t word);

/* --- Simulator: sim.c, only for tests --- */

/* Calls the function once, with ctx at address 0. Returns its status, or -1 if the code
 * does something the assembler should have refused. The arguments and the result are in sim.
 */
int32_t isa_sim_call(struct fsim *sim, const struct fasm_env *env, const uint32_t *code,
    size_t num_words);

/* --- Functions and texts: text.c --- */

/* For error messages: the registers of the arguments, i < FASM_MAX_ARGS. The first one is also that of results. */
const char *isa_arg_name(size_t i);
/* The beginning of a line that puts a number into the first one */
extern const char isa_load_arg[];
/* The instruction at the end of a function, and all that may be the last one */
extern const char isa_return[];
extern const char isa_ends[];

/* For the LLM: registers, instructions and memory access */
extern const char isa_manual[];
/* For the LLM: "Example ...:" and a function */
extern const char isa_example[];

/* Writes a function with the same name that passes its arguments to one of builtins.h, and fails if that
 * returns -1
 */
void isa_write_call(char *buf, size_t cap, const char *name, size_t num_args);

/* --- CPU: cpu.c, not in the host tests --- */

struct arch_esf;

/* Calls an assembled function and returns its status. While it runs, it can
 * use builtins_dispatch() of builtins.h. When builtins_time_is_up(), it ends at the next jump back.
 */
int32_t isa_call(uintptr_t code, void *ctx, const int32_t args[FASM_MAX_ARGS], int32_t *result);

/* Makes code that was just written visible to instruction fetches */
void isa_sync_code(void);

/* Where and why the CPU stopped. esf may be NULL. */
void isa_fault_info(const struct arch_esf *esf, uint32_t *pc, uint32_t *cause);

#endif
