/* Functions of the firmware for programs, and for the shell command call: call <name>
 *
 * To add one, write call_<name>() in calls.c and add a line here; everything else, including
 * what the LLM is told, follows from that. Arguments and result are numbers, -1 is an error. It
 * should not wait for long: nothing else runs in the meantime.
 * The watchdog resets the chip if a single call takes about a second.
 */
#ifndef CALLS_H
#define CALLS_H

#include <stdbool.h>
#include <stdint.h>

#include "board.h"
#include "fasm.h"

#ifdef BOARD_I2C
#define CALLS_I2C(X)                                                                              \
    X(i2c_read, 3, 0,                                                                             \
        "a0 = device address, a1 = register, a2 = number of bytes 1-3; result: the bytes as one " \
        "number, first byte highest, or -1 if the device does not answer")                        \
    X(i2c_write, 4, 0,                                                                            \
        "a0 = device address, a1 = register, a2 = value, a3 = number of bytes 0-3, highest "      \
        "first; result: 0, or -1 if the device does not answer. For a 16-bit command such as "    \
        "0x2400: a1 = 0x24, a2 = 0x00, a3 = 1")                                                   \
    X(i2c_direct_read, 3, 0,                                                                      \
        "reads without a register, for example the answer to a command: a0 = device address, "    \
        "a1 = number of bytes to skip, a2 = number of bytes after them 1-3; result as i2c_read")
#else
#define CALLS_I2C(X)
#endif

#ifdef BOARD_ANALOG
#define CALLS_ANALOG(X)                                                                           \
    X(adc_read, 1, 0,                                                                             \
        "for signals that change fast: a0 = GPIO number of an analog input; result: its voltage " \
        "right now in mV, or -1")
#else
#define CALLS_ANALOG(X)
#endif

/* X(name, number of arguments, flags, help). Up to 7 arguments, in a0, a1, ... */
#define CALLS(X)                                                                                  \
    X(pin_set, 2, FASM_CALL_USES_PIN | FASM_CALL_NO_RESULT, "a0 = pin, a1 = 1 on or 0 off")       \
    X(pin_get, 1, 0, "a0 = pin; result: 1 on, 0 off")                                             \
    X(notify, 1, FASM_CALL_NO_RESULT | FASM_CALL_PROGRAM_ONLY,                                                             \
        "a0 = number, which is shown to the user at once, and to you with the next message. Call " \
        "it when something happens, not in every run")                                            \
    X(pulse_us, 3, 0,                                                                             \
        "a0 = pin, a1 = 1 or 0, a2 = longest time to wait in microseconds; result: how many "    \
        "microseconds the next pulse is on (a1 = 1) or off (a1 = 0), or -1 if there is none")    \
    X(delay_us, 1, FASM_CALL_NO_RESULT | FASM_CALL_PROGRAM_ONLY,                                  \
        "waits: a0 = microseconds. A run may take 100 ms in all")                                 \
    X(time_us, 0, 0, "result: time in microseconds, to measure a duration as the difference of two")  \
    CALLS_ANALOG(X)                                                                               \
    CALLS_I2C(X)

#define CALL_INDEX(_name, _args, _flags, _help) CALL_##_name,
enum { CALLS(CALL_INDEX) NUM_CALLS };

extern const struct fasm_call calls[NUM_CALLS];

/* Time for one run of a program: call calls_begin() before */
#define CALLS_MAX_MS 100
void calls_begin(void);
bool calls_time_is_up(void);

/* Called by the program through isa_call(): arguments and index of the function */
int32_t calls_dispatch(int32_t a0, int32_t a1, int32_t a2, int32_t a3, int32_t a4, int32_t a5,
    int32_t a6, uint32_t index);

#endif
