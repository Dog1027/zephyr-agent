/* QEMU, to test everything else without the hardware. Zephyr simulates the pins. */
#ifndef PORT_H
#define PORT_H

#include <zephyr/toolchain.h>

/* As on the real board, because the prompt contains it and LLMs are rated with this port */
#define PORT_NAME "ESP32-C3"

#define PORT_GPIO_USABLE(n) ((n) < 22)
#define PORT_ADC_GPIO(ch)   (ch)
#define PORT_EXEC_ADDR(ptr) ((uintptr_t)(ptr))
#define PORT_RETAINED       __noinit

/* Optional: the value of the simulated sensor temp at first */
#define PORT_SIMULATED_TEMP 25

#endif
