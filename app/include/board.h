/* Hardware access. Most of it goes through Zephyr's drivers and the devicetree and works on
 * every board: the pins (agent-pins), the temperature (alias die-temp0) and the watchdog
 * (alias watchdog0).
 *
 * What Zephyr does not offer is in src/port/<name>/port.h, selected by CONFIG_APP_PORT:
 *   PORT_NAME               for the user and the LLM
 *   PORT_GPIO_SET, _CLEAR   addresses of the registers that switch the pins whose bits are 1
 *   PORT_GPIO_IN            address of the register with the levels
 *   PORT_GPIO_USABLE(n)     whether an agent pin may be GPIO n
 *   PORT_EXEC_ADDR(ptr)     where the CPU executes code that was written to ptr
 *   PORT_RETAINED           for variables that keep their value over a reset
 * and optionally PORT_AFTER_WRITE and PORT_FIXED_TEMP, see src/port/sim.
 */
#ifndef BOARD_H
#define BOARD_H

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/kernel.h>

#include "port.h"

/* Configures all pins as outputs at their safe level */
int board_init(void);

/* Levels of all GPIOs */
uint32_t board_gpio_read(void);

void board_gpio_write(uint8_t gpio, bool high);

/* Sets every pin in mask to its safe level */
void board_gpio_safe(uint32_t mask);

/* Called after each function */
void board_after_call(void);

/* Chip temperature in degrees Celsius. -ENOTSUP if the board has no sensor. */
int board_read_temp(int32_t *temp);

/* Resets the chip unless board_watchdog_feed() is called at least every 500 ms.
 * Without a watchdog in the devicetree, these do nothing.
 */
int board_watchdog_start(void);
void board_watchdog_feed(void);

#endif
