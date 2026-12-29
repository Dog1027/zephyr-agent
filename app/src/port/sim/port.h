/* QEMU: GPIO registers in RAM, to test everything else without the hardware */
#ifndef PORT_H
#define PORT_H

#include <zephyr/toolchain.h>

/* As on the real board, because the prompt contains it and LLMs are rated with this port */
#define PORT_NAME "ESP32-C3"

extern volatile uint32_t port_sim_gpio[3];

#define PORT_GPIO_SET   ((uint32_t)&port_sim_gpio[0])
#define PORT_GPIO_CLEAR ((uint32_t)&port_sim_gpio[1])
#define PORT_GPIO_IN    ((uint32_t)&port_sim_gpio[2])

#define PORT_GPIO_USABLE(n) ((n) < 22)
#define PORT_EXEC_ADDR(ptr) ((uintptr_t)(ptr))
#define PORT_RETAINED       __noinit

/* Optional: what the registers do in hardware, called after each write or function */
#define PORT_AFTER_WRITE port_sim_update
void port_sim_update(void);

/* Optional: a fixed temperature instead of the sensor */
#define PORT_FIXED_TEMP 25

#endif
