/* Checked assembler for the RV32IM subset described in README.md.
 *
 * Plain C without Zephyr dependencies or dynamic allocation, so the same code
 * runs on the MCU and in the host tests (tests/rvasm).
 */
#ifndef RVASM_H
#define RVASM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RVASM_MAX_WORDS   128 /* 512 bytes, one RAM slot */
#define RVASM_MAX_LABELS  32
#define RVASM_MAX_NAME    31
#define RVASM_MAX_TESTS   8
#define RVASM_MAX_ASSIGNS 32 /* total over all .test lines */
#define RVASM_MAX_CALLS   20000 /* total over all .test lines */
#define RVASM_PERIOD_STEP 10 /* ms */
#define RVASM_PERIOD_MAX  3600000

#define RVASM_R 0x1U
#define RVASM_W 0x2U

/* ctx.<name>: 32-bit field at ctx + offset (multiple of 4, at most 2044) */
struct rvasm_field {
    const char *name;
    uint16_t offset;
    uint8_t perm;
};

enum rvasm_reg_kind {
    RVASM_REG_OTHER = 0,
    RVASM_REG_GPIO_SET, /* written bits are GPIO numbers to be claimed and set */
    RVASM_REG_GPIO_CLEAR,
    RVASM_REG_GPIO_IN,
};

/* Hardware register, always accessed as 32 bits */
struct rvasm_reg {
    const char *name;
    uint32_t addr;
    uint32_t write_mask; /* writable bits; UINT32_MAX = any value */
    uint8_t perm;
    uint8_t kind; /* enum rvasm_reg_kind */
};

/* Output pin */
struct rvasm_pin {
    const char *name;
    const char *description;
    uint8_t gpio;
    uint8_t safe_level; /* 0 or 1: off, output when no function uses the pin */
    bool confirm; /* the user must agree before it is switched on */
};

/* The name tables are the whitelist: nothing else can be addressed. */
struct rvasm_env {
    const struct rvasm_field *fields;
    size_t num_fields;
    const struct rvasm_reg *regs;
    size_t num_regs;
    const struct rvasm_pin *pins;
    size_t num_pins;
    uint32_t gpio_busy; /* GPIOs used by other functions */
};

enum rvasm_err {
    RVASM_OK = 0,
    RVASM_E_SYNTAX,
    RVASM_E_DIRECTIVE,
    RVASM_E_INSN,
    RVASM_E_REG,
    RVASM_E_NAME,
    RVASM_E_PERM,
    RVASM_E_RANGE,
    RVASM_E_LABEL,
    RVASM_E_BACKWARD,
    RVASM_E_NO_RET,
    RVASM_E_UNINIT,
    RVASM_E_REG_MASK,
    RVASM_E_GPIO_BUSY,
    RVASM_E_TOO_LARGE,
};

enum rvasm_name_kind {
    RVASM_NAME_FIELD = 0,
    RVASM_NAME_REG,
    RVASM_NAME_PIN, /* value 1 = on, 0 = off */
};

/* One "name=value" of a .test line */
struct rvasm_assign {
    uint32_t value;
    uint8_t index; /* into env->fields, env->regs or env->pins */
    uint8_t kind; /* enum rvasm_name_kind */
};

struct rvasm_test {
    uint16_t line;
    uint8_t first; /* into assigns: inputs first, then expected values */
    uint8_t num_inputs;
    uint8_t num_expected;
    uint16_t calls; /* the function is called this many times before the comparison */
};

/* Result plus working memory (about 2 KB): do not put it on a small stack. */
struct rvasm {
    /* Valid when rvasm_assemble() returns RVASM_OK */
    char name[RVASM_MAX_NAME + 1];
    uint32_t period_ms;
    uint32_t gpio_used;
    uint32_t code[RVASM_MAX_WORDS];
    size_t num_words;
    struct rvasm_test tests[RVASM_MAX_TESTS];
    size_t num_tests;
    struct rvasm_assign assigns[RVASM_MAX_ASSIGNS];
    size_t num_assigns;
    uint32_t num_calls;

    /* Valid on failure; line 0 means the program as a whole */
    unsigned int err_line;
    char err_msg[96];

    /* Internal */
    const struct rvasm_env *env;
    const char *p;
    const char *end;
    unsigned int line;
    enum rvasm_err err;
    struct {
        const char *name;
        uint8_t len;
        bool defined;
        unsigned int line; /* first use */
        uint32_t init; /* registers written on every path that jumps here */
    } labels[RVASM_MAX_LABELS];
    size_t num_labels;
    struct {
        uint8_t word;
        uint8_t label;
        bool pending;
    } fixups[RVASM_MAX_WORDS];
    size_t num_fixups;
    uint32_t init; /* registers written on every path to this point */
    uint32_t known; /* registers holding a constant set by li */
    uint32_t value[32];
    bool terminated;
    bool has_period;
};

/* Parse, check and assemble. The caller must not run code[] unless this
 * returns RVASM_OK. src does not need to be NUL-terminated.
 */
enum rvasm_err rvasm_assemble(struct rvasm *as, const struct rvasm_env *env, const char *src,
    size_t len);

/* Stable identifier for the protocol, e.g. "REG_MASK" */
const char *rvasm_err_name(enum rvasm_err err);

#endif
