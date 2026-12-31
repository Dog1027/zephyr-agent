/* For the assembler and the instruction sets in src/isa/ only.
 *
 * Functions returning bool return false after an error, which is recorded in as.
 * They work on the current source line.
 */
#ifndef FASM_INTERNAL_H
#define FASM_INTERNAL_H

#include "fasm.h"

/* A piece of the source line */
struct fasm_token {
    const char *s;
    size_t len;
};

#define FASM_TOKEN_FMT    "%.*s"
#define FASM_TOKEN_ARG(t) ((int)((t).len > 32 ? 32 : (t).len)), (t).s

/* Records the first error only. Always returns false. */
__attribute__((format(printf, 4, 5))) bool fasm_fail_at(struct fasm *as, unsigned int line,
    enum fasm_err err, const char *fmt, ...);
#define FASM_FAIL(as, err, ...) fasm_fail_at((as), (as)->line, (err), __VA_ARGS__)

/* --- Reading operands --- */

bool fasm_accept(struct fasm *as, char c); /* false without an error if c is not next */
bool fasm_expect(struct fasm *as, char c);
struct fasm_token fasm_ident(struct fasm *as); /* empty if there is none */
bool fasm_token_is(struct fasm_token t, const char *s);
bool fasm_number(struct fasm *as, int64_t *out); /* -2^31 to 2^32-1 */
bool fasm_imm(struct fasm *as, int32_t min, int32_t max, int32_t *out);

/* A number or the name of a pin */
bool fasm_value(struct fasm *as, int64_t *out);

/* ctx.<field>, the only memory. Checks the permission and returns the offset in ctx. */
bool fasm_memory(struct fasm *as, bool store, int32_t *offset);

/* Name of a firmware function. Checks its arguments, which are in the CPU registers from
 * first_arg on; the result replaces the first one.
 */
bool fasm_call(struct fasm *as, uint8_t first_arg, uint32_t *index);

/* --- CPU registers, numbered 0-31 ---
 *
 * Every instruction must check what it reads, and then report what it writes.
 */

bool fasm_check_read(struct fasm *as, uint8_t r, struct fasm_token name);
void fasm_set_unknown(struct fasm *as, uint8_t r);
void fasm_set_const(struct fasm *as, uint8_t r, uint32_t value);

/* --- Output --- */

bool fasm_emit(struct fasm *as, uint32_t word);
/* Reads a label and emits a jump to it, completed later by isa_patch_jump() */
bool fasm_jump(struct fasm *as, uint32_t word);
/* The last instruction never continues with the next one */
void fasm_terminate(struct fasm *as);

#endif
