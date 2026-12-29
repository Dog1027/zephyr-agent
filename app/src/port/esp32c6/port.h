#ifndef PORT_H
#define PORT_H

#include <esp_attr.h>
#include <soc/soc.h>

#define PORT_NAME "ESP32-C6"

/* GPIO12-13 are USB, GPIO24-30 are the flash */
#define PORT_GPIO_USABLE(n) ((n) < 12 || ((n) > 13 && (n) < 24))
#define PORT_ADC_GPIO(ch)   (ch)

/* Code and data use the same address. Zephyr's memory protection covers it, but only for data
 * accesses: see PMP_NO_LOCK_GLOBAL.
 */
#define PORT_EXEC_ADDR(ptr) MAP_DRAM_TO_IRAM((uintptr_t)(ptr))

#define PORT_RETAINED RTC_NOINIT_ATTR

#endif
