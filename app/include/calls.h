/* Functions of the firmware that programs can use: call <name>
 *
 * To add one, write call_<name>() in calls.c and add a line here; everything else, including
 * what the LLM is told, follows from that. It should not wait: all programs share one thread.
 * The watchdog resets the chip if a single call takes about a second.
 */
#ifndef CALLS_H
#define CALLS_H

#include <stdint.h>

#include <zephyr/devicetree.h>

#include "fasm.h"

/* The I2C bus for programs is the alias agent-i2c in the overlay of the board */
#if defined(CONFIG_I2C) && DT_NODE_HAS_STATUS(DT_ALIAS(agent_i2c), okay)
#define CALLS_I2C(X)                                                                              \
    X(i2c_read, 3, 0,                                                                             \
        "a0 = device address, a1 = register, a2 = number of bytes 1-3; result: the bytes as one " \
        "number, first byte highest, or -1 if the device does not answer")                        \
    X(i2c_write, 4, 0,                                                                            \
        "a0 = device address, a1 = register, a2 = value, a3 = number of bytes 0-3, highest "      \
        "first; result: 0, or -1 if the device does not answer")
#else
#define CALLS_I2C(X)
#endif

/* X(name, number of arguments, flags, help). Up to 7 arguments, in a0, a1, ... */
#define CALLS(X)                                                                                  \
    X(pin_set, 2, FASM_CALL_USES_PIN | FASM_CALL_NO_RESULT, "a0 = pin, a1 = 1 on or 0 off")       \
    X(pin_get, 1, 0, "a0 = pin; result: 1 on, 0 off")                                             \
    CALLS_I2C(X)

#define CALL_INDEX(_name, _args, _flags, _help) CALL_##_name,
enum { CALLS(CALL_INDEX) NUM_CALLS };

extern const struct fasm_call calls[NUM_CALLS];

/* Called by the program through isa_call(): arguments and index of the function */
int32_t calls_dispatch(int32_t a0, int32_t a1, int32_t a2, int32_t a3, int32_t a4, int32_t a5,
    int32_t a6, uint32_t index);

#endif
