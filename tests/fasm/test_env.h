/* Name tables shared by the host tests */
#ifndef TEST_ENV_H
#define TEST_ENV_H

#include "fasm.h"

#define CTX_IN_SIZE 12 /* read-only part of ctx */
#define CTX_SIZE    44

static const struct fasm_field test_fields[] = {
    { "time_ms", 0, FASM_R },
    { "temp", 4, FASM_R },
    { "gpio", 8, FASM_R },
    { "door", 8, FASM_R }, /* for the example in docs/devicetree.md */
    { "button", 8, FASM_R }, /* for docs/assembly.md */
    { "s0", 12, FASM_R | FASM_W },
    { "s1", 16, FASM_R | FASM_W },
    { "s2", 20, FASM_R | FASM_W },
    { "s3", 24, FASM_R | FASM_W },
    { "s4", 28, FASM_R | FASM_W },
    { "s5", 32, FASM_R | FASM_W },
    { "s6", 36, FASM_R | FASM_W },
    { "s7", 40, FASM_R | FASM_W },
};

static const struct fasm_builtin test_builtins[] = {
    { "set_pin", "", 2, FASM_BUILTIN_USES_PIN },
    { "read_pin", "", 1, 0 },
    { "four", "", 4, 0 },
    { "read_i2c", "", 3, 0 },
    { "send_pulse_us", "", 3, FASM_BUILTIN_USES_PIN },
    { "measure_pulse_us", "", 3, FASM_BUILTIN_MEASURES },
    { "wait_us", "", 1, 0 },
    { "read_time_us", "", 0, 0 },
};

static const struct fasm_pin test_pins[] = {
    { "fan", "Fan", 10, false, false },
    { "led", "LED", 8, false, false },
    { "water_pump", "Pump", 5, false, false },
    { "button", "Button", 9, false, true },
    { "d2", "TRIG", 2, false, false }, /* these for the README */
    { "d3", "ECHO", 3, false, true },
};

static const struct fasm_env test_env = {
    .fields = test_fields,
    .num_fields = sizeof(test_fields) / sizeof(test_fields[0]),
    .builtins = test_builtins,
    .num_builtins = sizeof(test_builtins) / sizeof(test_builtins[0]),
    .pins = test_pins,
    .num_pins = sizeof(test_pins) / sizeof(test_pins[0]),
};

#endif
