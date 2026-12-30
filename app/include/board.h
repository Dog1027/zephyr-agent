/* Hardware access. Most of it goes through Zephyr's drivers and the devicetree and works on
 * every board: the pins and analog inputs (agent) and the watchdog (alias
 * watchdog0).
 *
 * What Zephyr does not offer is in src/port/<name>/port.h, selected by CONFIG_APP_PORT:
 *   PORT_NAME               for the user and the LLM
 *   PORT_ADC_GPIO(ch)       the GPIO of an ADC channel
 *   PORT_GPIO_USABLE(n)     whether an agent pin may be GPIO n
 *   PORT_EXEC_ADDR(ptr)     where the CPU executes code that was written to ptr
 *   PORT_RETAINED           for variables that keep their value over a reset
 */
#ifndef BOARD_H
#define BOARD_H

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/kernel.h>

#include <zephyr/devicetree.h>

#include "agent_node.h"
#include "port.h"

/* The property i2c of the node agent is the bus that the command i2c may use, and that of i2c_read and
 * i2c_write in assembly
 */
#if DT_NODE_HAS_PROP(AGENT_NODE, i2c)
#ifndef CONFIG_I2C
#error "agent: i2c needs CONFIG_I2C"
#endif
#if !DT_NODE_HAS_STATUS(DT_PHANDLE(AGENT_NODE, i2c), okay)
#error "agent: i2c points to a disabled node"
#endif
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
#endif

#if AGENT_NUM_ANALOG > 0
#ifndef CONFIG_ADC
#error "agent: analog inputs need CONFIG_ADC"
#endif
/* A single sample of the analog input at this GPIO, in millivolts, or a negative error */
int32_t board_sample_analog(uint8_t gpio);
#ifdef CONFIG_ADC_EMUL
/* False if there is no such input */
bool board_simulate_analog(const char *name, int32_t mv);
#endif
#endif

/* Resets the chip unless board_watchdog_feed() is called at least every 500 ms.
 * Without a watchdog in the devicetree, these do nothing.
 */
int board_watchdog_start(void);
void board_watchdog_feed(void);

#endif
