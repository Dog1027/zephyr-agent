/* Hardware access. Boards other than the ESP32-C3 (QEMU) get simulated GPIO
 * registers in RAM, so that the runtime can be tested without the hardware.
 */
#ifndef BOARD_H
#define BOARD_H

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/kernel.h>

#ifdef CONFIG_SOC_SERIES_ESP32C3

#include <esp_attr.h>
#include <soc/gpio_reg.h>
#include <soc/soc.h>

#define BOARD_GPIO_OUT_W1TS GPIO_OUT_W1TS_REG
#define BOARD_GPIO_OUT_W1TC GPIO_OUT_W1TC_REG
#define BOARD_GPIO_IN       GPIO_IN_REG

/* The same SRAM has a data bus and an instruction bus address */
#define BOARD_EXEC_ADDR(ptr) MAP_DRAM_TO_IRAM((uintptr_t)(ptr))

/* Not initialised at boot: keeps its value over a reset, not over power loss */
#define BOARD_RETAINED RTC_NOINIT_ATTR

#else

extern volatile uint32_t board_sim_gpio[3];

#define BOARD_GPIO_OUT_W1TS ((uint32_t)&board_sim_gpio[0])
#define BOARD_GPIO_OUT_W1TC ((uint32_t)&board_sim_gpio[1])
#define BOARD_GPIO_IN       ((uint32_t)&board_sim_gpio[2])

#define BOARD_EXEC_ADDR(ptr) ((uintptr_t)(ptr))
#define BOARD_RETAINED       __noinit

#endif

/* Configures all pins as outputs at their safe level */
int board_init(void);

/* Levels of all GPIOs */
uint32_t board_gpio_read(void);

void board_gpio_write(uint8_t gpio, bool high);

/* Sets every pin in mask to its safe level */
void board_gpio_safe(uint32_t mask);

/* Called after each function: applies the simulated registers */
void board_after_call(void);

/* Chip temperature in degrees Celsius */
int board_read_temp(int32_t *temp);

/* Resets the chip unless board_watchdog_feed() is called at least every 500 ms */
int board_watchdog_start(void);
void board_watchdog_feed(void);

#endif
