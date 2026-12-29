#ifndef PORT_H
#define PORT_H

#include <esp_attr.h>
#include <soc/gpio_reg.h>
#include <soc/soc.h>

#define PORT_NAME "ESP32-C3"

#define PORT_GPIO_SET   GPIO_OUT_W1TS_REG
#define PORT_GPIO_CLEAR GPIO_OUT_W1TC_REG
#define PORT_GPIO_IN    GPIO_IN_REG

/* GPIO12-17 are the flash, GPIO18-19 are USB */
#define PORT_GPIO_USABLE(n) ((n) < 12 || ((n) > 19 && (n) < 22))

/* The same SRAM has a data bus and an instruction bus address */
#define PORT_EXEC_ADDR(ptr) MAP_DRAM_TO_IRAM((uintptr_t)(ptr))

#define PORT_RETAINED RTC_NOINIT_ATTR

#endif
