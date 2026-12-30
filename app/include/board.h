/* Hardware access. Most of it goes through Zephyr's drivers and the devicetree and works on
 * every board: the pins (agent-pins), the temperature (alias die-temp0) and the watchdog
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

#include "port.h"

/* The I2C bus for the LLM: see dts/bindings/agent-i2c.yaml */
#if DT_NODE_EXISTS(DT_ALIAS(agent_i2c))
#error "agent-i2c is no longer an alias, but a node: agent-i2c { compatible = \"agent-i2c\"; bus = <&i2c0>; };"
#endif
#if defined(CONFIG_I2C) && DT_NODE_HAS_STATUS(DT_PATH(agent_i2c), okay)
#if !DT_NODE_HAS_PROP(DT_PATH(agent_i2c), bus)
#error "agent-i2c needs compatible = \"agent-i2c\" and bus = <&i2c0>"
#elif !DT_NODE_HAS_STATUS(DT_PHANDLE(DT_PATH(agent_i2c), bus), okay)
#error "agent-i2c: bus points to a disabled node"
#endif
#define BOARD_I2C DT_PHANDLE(DT_PATH(agent_i2c), bus)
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

/* Analog inputs: the child nodes of agent-analog. See inputs.h for their names. */
#if defined(CONFIG_ADC) && DT_NODE_EXISTS(DT_PATH(agent_analog))
#if DT_CHILD_NUM_STATUS_OKAY(DT_PATH(agent_analog)) > 0
#define BOARD_ANALOG DT_PATH(agent_analog)
#endif
#endif

#ifdef BOARD_ANALOG

/* int board_read_<name>(int32_t *mv): the average of several samples, 0 or a negative error */
#define BOARD_READ_ANALOG(node)    _CONCAT(board_read_, DT_NODE_FULL_NAME_TOKEN(node))
#define BOARD_DECLARE_ANALOG(node) int BOARD_READ_ANALOG(node)(int32_t *mv);
DT_FOREACH_CHILD_STATUS_OKAY(BOARD_ANALOG, BOARD_DECLARE_ANALOG)

/* A single sample of the analog input at this GPIO, in millivolts, or a negative error */
int32_t board_sample_analog(uint8_t gpio);
#ifdef CONFIG_ADC_EMUL
/* False if there is no such input */
bool board_simulate_analog(const char *name, int32_t mv);
#endif
#endif

/* Values of sensors with a Zephyr driver: the child nodes of agent-sensors */
#if defined(CONFIG_SENSOR) && DT_NODE_EXISTS(DT_PATH(agent_sensors))
#if DT_CHILD_NUM_STATUS_OKAY(DT_PATH(agent_sensors)) > 0
#define BOARD_SENSORS DT_PATH(agent_sensors)
#endif
#endif

#ifdef BOARD_SENSORS
/* int board_read_<name>(int32_t *value): 0 or a negative error */
#define BOARD_READ_SENSOR(node)    _CONCAT(board_read_, DT_NODE_FULL_NAME_TOKEN(node))
#define BOARD_DECLARE_SENSOR(node) int BOARD_READ_SENSOR(node)(int32_t *value);
DT_FOREACH_CHILD_STATUS_OKAY(BOARD_SENSORS, BOARD_DECLARE_SENSOR)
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
