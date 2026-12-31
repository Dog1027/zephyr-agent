/* What the child nodes of agent can do in a rule. This follows from their class in Zephyr:
 *
 *   class                 in a condition               in an action
 *   gpio-leds             NAME, on or off              pin NAME on|off|toggle|blink
 *   gpio-keys             NAME, on or off              -
 *   any sensor driver     NAME.CHANNEL, numbers        -
 *
 * There is code for each class, but not for a single sensor: the driver tells which channels it has.
 * Nothing reads in the background. A sensor is read when somebody wants a value, but at most once per
 * second, because many sensors cannot do it faster.
 */
#ifndef DEVICES_H
#define DEVICES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/sys/util.h>

#include "names.h"

#define NUM_SENSORS AGENT_NUM_SENSORS
#define NUM_DEVICES (NUM_PINS + NUM_SENSORS)
#define DEVICES_MAX_VALUE_NAME (NAMES_MAX_PIN + 1 + 30) /* with the longest channel */

/* Numbers are in thousandths */
#define MILLI 1000

/* Reports nodes that cannot be used */
void devices_init(void);

const char *devices_name(size_t i);
const char *devices_description(size_t i);
/* For the LLM: where it is possible in a rule, and with what */
void devices_describe(size_t i, char *buf, size_t cap);
/* led may only use the outputs in the node agent, i2c its bus, and gpio, if it is configured, all pins of the chip.
 * False and an error for the LLM if the line uses something else. gpios: what it switches on, bits are numbers.
 */
bool devices_check_command(const char *line, uint32_t *gpios, char *error, size_t cap);
/* The first device that cmd may use, as it is written in the command. False if there is none. */
bool devices_command_example(const char *cmd, char *buf, size_t cap);
/* Index, or -1 */
int devices_find(const char *name);

/* --- Values: a pin, or a channel of a sensor. They have fixed numbers, below DEVICES_NUM_VALUES. --- */

#define DEVICES_NUM_VALUES (NUM_PINS + NUM_SENSORS * 128)

/* -1 if there is no such value. A sensor that has never answered may have all channels. */
int devices_find_value(const char *name);
/* The first one with -1, and -1 after the last one. Without channels of sensors that never answered. */
int devices_next_value(int previous);
void devices_value_name(int value, char *buf, size_t cap);
/* Index of the pin or sensor */
size_t devices_of_value(int value);
/* "" if it has none */
const char *devices_value_unit(int value);
/* 0, or a negative error. A sensor may fail twice in a row, then it has no value. */
int devices_read(int value, int64_t *milli);
/* Without zeros at the end: 24.5 */
void devices_format(int64_t milli, char *buf, size_t cap);

#ifdef CONFIG_SENSOR_GENERIC_EMUL
/* For the tests in QEMU. False if there is no such simulated value. */
bool devices_simulate(const char *name, int64_t milli);
#endif

#endif
