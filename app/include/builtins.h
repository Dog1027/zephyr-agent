/* Functions of the firmware, for loaded functions, rules and the shell command function call
 *
 * To add one, write builtin_<name>() in builtins.c and add a line here; everything else, including
 * what the LLM is told, follows from that. Its name says what it does,
 * such as read_pin. Arguments and result are numbers, -1 is an error, 0 if there is nothing to return. It
 * should not wait for long: nothing else runs in the meantime.
 * The watchdog resets the chip if a single call takes about a second.
 */
#ifndef BUILTINS_H
#define BUILTINS_H

#include <stdbool.h>
#include <stdint.h>

#include "agent_node.h"
#include "board.h"
#include "fasm.h"

#if DT_NODE_HAS_PROP(AGENT_NODE, i2c)
#define BUILTINS_I2C(X)                                                                              \
    X(read_i2c, 3, 0,                                                                             \
        "a0 = device address, a1 = register, a2 = number of bytes 1-3; result: the bytes as one " \
        "number, first byte highest, or -1 if the device does not answer")                        \
    X(write_i2c, 4, 0,                                                                            \
        "a0 = device address, a1 = register, a2 = value, a3 = number of bytes 0-3, highest "      \
        "first; result: 0, or -1 if the device does not answer. For a 16-bit command such as "    \
        "0x2400: a1 = 0x24, a2 = 0x00, a3 = 1")                                                   \
    X(read_i2c_direct, 3, 0,                                                                      \
        "reads without a register, for example the answer to a command: a0 = device address, "    \
        "a1 = number of bytes to skip, a2 = number of bytes after them 1-3; result as read_i2c")
#else
#define BUILTINS_I2C(X)
#endif

#if AGENT_NUM_ANALOG > 0
#define BUILTINS_ANALOG(X)                                                                           \
    X(read_analog_mv, 1, 0,                                                                             \
        "for signals that change fast: a0 = GPIO number of an analog input; result: its voltage " \
        "right now in mV, or -1")
#else
#define BUILTINS_ANALOG(X)
#endif

/* X(name, number of arguments, flags, help). Up to 7 arguments, in a0, a1, ... */
#define BUILTINS(X)                                                                                  \
    X(set_pin, 2, FASM_BUILTIN_USES_PIN, "a0 = pin, a1 = 1 on or 0 off")       \
    X(read_pin, 1, 0, "a0 = pin; result: 1 on, 0 off")                                             \
    X(notify_user, 1, FASM_BUILTIN_NOT_IN_SHELL,                                                             \
        "a0 = number, which is shown to the user at once, and to you with the next message. Call " \
        "it when something happens, not in every run")                                            \
    X(send_pulse_us, 3, FASM_BUILTIN_USES_PIN,                                                     \
        "a0 = pin, a1 = 1 or 0, a2 = microseconds: switches the pin on (a1 = 1) or off (a1 = 0) for so long, then back")  \
    X(measure_pulse_us, 3, FASM_BUILTIN_MEASURES,                                                                             \
        "only measures, it sends nothing: a0 = pin, a1 = 1 or 0, a2 = longest time to wait in microseconds; result: how many "    \
        "microseconds the next pulse is on (a1 = 1) or off (a1 = 0), or -1 if there is none")    \
    X(wait_us, 1, FASM_BUILTIN_NOT_IN_SHELL,                                  \
        "waits: a0 = microseconds. A run may take 100 ms in all")                                 \
    X(read_time_us, 0, 0, "result: time in microseconds, to measure a duration as the difference of two")  \
    BUILTINS_ANALOG(X)                                                                               \
    BUILTINS_I2C(X)

#define BUILTIN_INDEX(_name, _args, _flags, _help) BUILTIN_##_name,
enum { BUILTINS(BUILTIN_INDEX) NUM_BUILTINS };

extern const struct fasm_builtin builtins[NUM_BUILTINS];

/* Time for one run of a function: call builtins_begin() before */
#define BUILTINS_MAX_MS 100
void builtins_begin(void);
bool builtins_time_is_up(void);

/* Called by a loaded function through isa_call(): arguments and index of the built-in one */
int32_t builtins_dispatch(int32_t a0, int32_t a1, int32_t a2, int32_t a3, int32_t a4, int32_t a5,
    int32_t a6, uint32_t index);

#endif
