/* Hardware access. Most of it goes through Zephyr's drivers and the devicetree and works on
 * every board: the pins and inputs (agent), the temperature (alias die-temp0) and the watchdog
 * (alias watchdog0).
 *
 * What Zephyr does not offer is in src/port/<name>/port.h, selected by CONFIG_APP_PORT:
 *   PORT_NAME               for the user and the LLM
 *   PORT_ADC_GPIO(ch)       the GPIO of an ADC channel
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

#include "agent_node.h"
#include "port.h"

#if defined(CONFIG_I2C) && DT_NODE_HAS_PROP(AGENT_NODE, i2c)
#define BOARD_I2C DT_PHANDLE(AGENT_NODE, i2c)
#if !DT_NODE_HAS_STATUS(BOARD_I2C, okay)
#error "agent: i2c points to a disabled node"
#endif
/* Its first label in the devicetree, for the commands of Zephyr: "i2c0" */
#define BOARD_I2C_LABEL(label) STRINGIFY(label),
#define BOARD_I2C_NAME GET_ARG_N(1, DT_FOREACH_NODELABEL(BOARD_I2C, BOARD_I2C_LABEL))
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

/* int board_read_<name>(int32_t *value) for each analog input and sensor of the node agent: 0
 * or a negative error. See inputs.h for their names.
 */
#define BOARD_READ(node)    _CONCAT(board_read_, AGENT_TOKEN(node))
#define BOARD_DECLARE(node) int BOARD_READ(node)(int32_t *value);
AGENT_ANALOG(BOARD_DECLARE)
AGENT_SENSORS(BOARD_DECLARE)

#if AGENT_NUM_ANALOG > 0
#ifndef CONFIG_ADC
#error "agent: analog inputs need CONFIG_ADC"
#endif
#define BOARD_ANALOG
/* A single sample of the analog input at this GPIO, in millivolts, or a negative error */
int32_t board_sample_analog(uint8_t gpio);
#ifdef CONFIG_ADC_EMUL
/* False if there is no such input */
bool board_simulate_analog(const char *name, int32_t mv);
#endif
#endif

#if AGENT_NUM_SENSORS > 0
#ifndef CONFIG_SENSOR
#error "agent: sensors need CONFIG_SENSOR"
#endif
#define BOARD_SENSORS
#ifdef CONFIG_SENSOR_GENERIC_EMUL
/* False if there is no such value. Before scale, up to 4000. */
bool board_simulate_sensor(const char *name, int32_t value);
#endif
#endif

/* Chip temperature in degrees Celsius. -ENOTSUP if the board has no sensor. */
int board_read_temp(int32_t *temp);

/* Resets the chip unless board_watchdog_feed() is called at least every 500 ms.
 * Without a watchdog in the devicetree, these do nothing.
 */
int board_watchdog_start(void);
void board_watchdog_feed(void);

#endif
