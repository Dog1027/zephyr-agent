/* Hardware access. Most of it goes through Zephyr's drivers and the devicetree and works on
 * every board: the pins (agent-pins), the temperature (alias die-temp0) and the watchdog
 * (alias watchdog0).
 *
 * What Zephyr does not offer is in src/port/<name>/port.h, selected by CONFIG_APP_PORT:
 *   PORT_NAME               for the user and the LLM
 *   PORT_GPIO_USABLE(n)     whether an agent pin may be GPIO n
 *   PORT_EXEC_ADDR(ptr)     where the CPU executes code that was written to ptr
 *   PORT_RETAINED           for variables that keep their value over a reset
 * and optionally PORT_SIMULATED_TEMP, see src/port/sim.
 */
#ifndef BOARD_H
#define BOARD_H

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/kernel.h>

#include <zephyr/devicetree.h>

#include "port.h"

/* The I2C bus for the LLM has the alias agent-i2c in the overlay of the board */
#if defined(CONFIG_I2C) && DT_NODE_HAS_STATUS(DT_ALIAS(agent_i2c), okay)
#define BOARD_I2C DT_ALIAS(agent_i2c)
#endif

/* Configures all agent pins and switches the outputs off */
int board_init(void);

/* By GPIO number. On and off as in the devicetree: active-low pins are on when low. Other
 * GPIOs are ignored and always off, and inputs cannot be set.
 */
void board_pin_set(uint8_t gpio, bool on);
bool board_pin_is_on(uint8_t gpio);

/* Switches off all pins in mask, whose bits are GPIO numbers */
void board_pins_off(uint32_t mask);

#ifdef CONFIG_GPIO_EMUL
/* Changes the level of an input, on or off as in the devicetree */
void board_simulate_input(uint8_t gpio, bool on);
void board_simulate_temp(int32_t temp);
#endif

/* Chip temperature in degrees Celsius. -ENOTSUP if the board has no sensor. */
int board_read_temp(int32_t *temp);

/* Resets the chip unless board_watchdog_feed() is called at least every 500 ms.
 * Without a watchdog in the devicetree, these do nothing.
 */
int board_watchdog_start(void);
void board_watchdog_feed(void);

#endif
