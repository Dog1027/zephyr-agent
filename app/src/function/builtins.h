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

/* For each I2C bus in agent, with its name: read_i2c0 and so on */
#define BUILTINS_OF_BUS(X, bus)                                                                     \
    X(read_##bus, 3, 0, "(address, reg, count) - reads 1 to 3 bytes from a register of a device; returns them as one " \
        "number, first byte highest, or -1 if the device does not answer")                          \
    X(write_##bus, 4, 0, "(address, reg, value, count) - writes 0 to 3 bytes, highest first; returns 0, or -1 if the " \
        "device does not answer. For a 16-bit command such as 0x2400: reg 0x24, value 0x00, count 1") \
    X(read_##bus##_direct, 3, 0, "(address, skip, count) - reads without a register, for example the answer to a command: " \
        "leaves out skip bytes, then returns 1 to 3 bytes as read_" #bus)
#define BUILTINS_OF_BUS_NAME(X, name) BUILTINS_OF_BUS(X, name) /* expands the name first */
#define BUILTINS_IF_BUS(node, X) COND_CODE_1(AGENT_IS_BUS(node), (BUILTINS_OF_BUS_NAME(X, AGENT_TOKEN(node))), ())
#define BUILTINS_I2C(X) DT_FOREACH_CHILD_STATUS_OKAY_VARGS(AGENT_NODE, BUILTINS_IF_BUS, X)

#if AGENT_NUM_ANALOG > 0
#define BUILTINS_ANALOG(X)                                                                          \
    X(read_analog_mv, 1, 0, "(gpio) - for signals that change fast: returns the voltage of an analog input right now in " \
        "mV, or -1; gpio is its number")
#else
#define BUILTINS_ANALOG(X)
#endif

/* X(name, number of arguments, flags, help). The help starts with the names of the arguments, as in C, at most
 * FASM_MAX_ARGS. No registers in it: they depend on the CPU, see src/isa/.
 */
#define BUILTINS(X)                                                                                 \
    X(set_pin, 2, FASM_BUILTIN_USES_PIN, "(pin, on) - switches an output; on is 1 or 0")            \
    X(read_pin, 1, 0, "(pin) - returns 1 if it is on, 0 if off")                                    \
    X(notify_user, 1, FASM_BUILTIN_NOT_IN_SHELL, "(number) - shows it to the user at once, and to you with the next " \
        "message. Call it when something happens, not in every run")                                \
    X(send_pulse_us, 3, FASM_BUILTIN_USES_PIN, "(pin, on, us) - switches an output on (on is 1) or off (0) for so many " \
        "microseconds, then back")                                                                  \
    X(measure_pulse_us, 3, FASM_BUILTIN_MEASURES, "(pin, on, max_us) - only measures, it sends nothing: waits for the next " \
        "pulse, at most max_us, and returns how many microseconds the pin is on (on is 1) or off (0), or -1 if there is none") \
    X(wait_us, 1, FASM_BUILTIN_NOT_IN_SHELL, "(us) - waits so many microseconds. A run may take 100 ms in all") \
    X(read_time_us, 0, 0, "() - returns the time in microseconds, to measure a duration as the difference of two") \
    BUILTINS_ANALOG(X)                                                                              \
    BUILTINS_I2C(X)

#define BUILTIN_INDEX(_name, _args, _flags, _help) BUILTIN_##_name,
enum { BUILTINS(BUILTIN_INDEX) NUM_BUILTINS };

extern const struct fasm_builtin builtins[NUM_BUILTINS];

/* Around one run of a function, or a call of a built-in one. slot: see functions.h, caller: for notify_user. */
void builtins_begin(uint8_t slot, const char *caller);
void builtins_end(uint8_t slot);
/* So long after builtins_begin() */
#define BUILTINS_MAX_MS 100
bool builtins_time_is_up(void);

/* Called by a loaded function through isa_call(): arguments and index of the built-in one */
int32_t builtins_dispatch(int32_t a0, int32_t a1, int32_t a2, int32_t a3, int32_t a4, int32_t a5,
    int32_t a6, uint32_t index);

#endif
