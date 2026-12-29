/* Checked assembler for the language described in README.md. The instruction set is
 * exchangeable, see isa.h.
 *
 * Plain C without Zephyr dependencies or dynamic allocation, so the same code
 * runs on the MCU and in the host tests (tests/fasm).
 */
#ifndef FASM_H
#define FASM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FASM_MAX_WORDS   128 /* 512 bytes, one RAM slot */
#define FASM_MAX_LABELS  32
#define FASM_MAX_NAME    31
#define FASM_PERIOD_STEP 10 /* ms */
#define FASM_PERIOD_MAX  3600000

#define FASM_R 0x1U
#define FASM_W 0x2U

/* ctx.<name>: 32-bit field at ctx + offset (multiple of 4, at most 2044) */
struct fasm_field {
    const char *name;
    uint16_t offset;
    uint8_t perm;
};

enum fasm_reg_kind {
    FASM_REG_OTHER = 0,
    FASM_REG_GPIO_SET, /* written bits are GPIO numbers to be claimed and set */
    FASM_REG_GPIO_CLEAR,
    FASM_REG_GPIO_IN,
};

/* Hardware register, always accessed as 32 bits */
struct fasm_reg {
    const char *name;
    uint32_t addr;
    uint32_t write_mask; /* writable bits; UINT32_MAX = any value */
    uint8_t perm;
    uint8_t kind; /* enum fasm_reg_kind */
};

/* Output pin */
struct fasm_pin {
    const char *name;
    const char *description;
    uint8_t gpio;
    uint8_t safe_level; /* 0 or 1: off, output when no function uses the pin */
    bool confirm; /* the user must agree before it is switched on */
};

/* The name tables are the whitelist: nothing else can be addressed. */
struct fasm_env {
    const struct fasm_field *fields;
    size_t num_fields;
    const struct fasm_reg *regs;
    size_t num_regs;
    const struct fasm_pin *pins;
    size_t num_pins;
    uint32_t gpio_busy; /* GPIOs used by other functions */
};

enum fasm_err {
    FASM_OK = 0,
    FASM_E_SYNTAX,
    FASM_E_DIRECTIVE,
    FASM_E_INSN,
    FASM_E_REG,
    FASM_E_NAME,
    FASM_E_PERM,
    FASM_E_RANGE,
    FASM_E_LABEL,
    FASM_E_BACKWARD,
    FASM_E_NO_RET,
    FASM_E_UNINIT,
    FASM_E_REG_MASK,
    FASM_E_GPIO_BUSY,
    FASM_E_TOO_LARGE,
};

/* Result plus working memory (about 2 KB): do not put it on a small stack. */
struct fasm {
    /* Valid when fasm_assemble() returns FASM_OK */
    char name[FASM_MAX_NAME + 1];
    uint32_t period_ms; /* 0 without .period: to be run once */
    uint32_t gpio_used;
    uint32_t code[FASM_MAX_WORDS];
    size_t num_words;

    /* Valid on failure; line 0 means the program as a whole */
    unsigned int err_line;
    char err_msg[96];

    /* Internal */
    const struct fasm_env *env;
    const char *p;
    const char *end;
    unsigned int line;
    enum fasm_err err;
    struct {
        const char *name;
        uint8_t len;
        bool defined;
        unsigned int line; /* first use */
        uint32_t init; /* registers written on every path that jumps here */
    } labels[FASM_MAX_LABELS];
    size_t num_labels;
    struct {
        uint8_t word;
        uint8_t label;
        bool pending;
    } fixups[FASM_MAX_WORDS];
    size_t num_fixups;
    uint32_t init; /* registers written on every path to this point */
    uint32_t known; /* registers holding a known constant */
    uint32_t value[32];
    bool terminated;
    bool has_period;
};

/* Parse, check and assemble. The caller must not run code[] unless this
 * returns FASM_OK. src does not need to be NUL-terminated.
 */
enum fasm_err fasm_assemble(struct fasm *as, const struct fasm_env *env, const char *src,
    size_t len);

/* Stable identifier for the protocol, e.g. "REG_MASK" */
const char *fasm_err_name(enum fasm_err err);

#endif
