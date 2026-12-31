#include "fn_env.h"

#include <zephyr/sys/util.h>

#include "builtins.h"

#define FIELD(_name, _member, _perm)                                                              \
    {                                                                                             \
        .name = (_name), .offset = offsetof(struct fn_ctx, _member), .perm = (_perm)              \
    }

/* pin[] has the same order as pins[] */
#define PIN_FIELD(node) FIELD(AGENT_NAME(node), pin[PIN_INDEX(node)], FASM_R),

static const struct fasm_field fields[] = {
    FIELD("time_ms", time_ms, FASM_R),
    AGENT_PINS(PIN_FIELD)
    FIELD("s0", s[0], FASM_R | FASM_W),
    FIELD("s1", s[1], FASM_R | FASM_W),
    FIELD("s2", s[2], FASM_R | FASM_W),
    FIELD("s3", s[3], FASM_R | FASM_W),
    FIELD("s4", s[4], FASM_R | FASM_W),
    FIELD("s5", s[5], FASM_R | FASM_W),
    FIELD("s6", s[6], FASM_R | FASM_W),
    FIELD("s7", s[7], FASM_R | FASM_W),
};

const struct fasm_env fn_env = {
    .fields = fields,
    .num_fields = ARRAY_SIZE(fields),
    .builtins = builtins,
    .num_builtins = NUM_BUILTINS,
    .pins = pins,
    .num_pins = ARRAY_SIZE(pins),
};
