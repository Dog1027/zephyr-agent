#ifndef PORT_H
#define PORT_H

#include <esp_attr.h>
#include <soc/soc.h>

#define PORT_NAME "ESP32-C3"

/* GPIO12-17 are the flash, GPIO18-19 are USB */
#define PORT_GPIO_USABLE(n) ((n) < 12 || ((n) > 19 && (n) < 22))
#define PORT_ADC_GPIO(ch)   (ch)

/* The same SRAM has a data bus and an instruction bus address */
#define PORT_EXEC_ADDR(ptr) MAP_DRAM_TO_IRAM((uintptr_t)(ptr))

#define PORT_RETAINED RTC_NOINIT_ATTR

#endif
