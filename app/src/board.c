#include "board.h"

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/drivers/watchdog.h>
#include <zephyr/sys/util.h>

#include "names.h"

BUILD_ASSERT((PINS_MASK & 0x000FF000U) == 0, "GPIO12-17 are flash, GPIO18-19 are USB");

static void write_reg(uint32_t addr, uint32_t value)
{
    *(volatile uint32_t *)(uintptr_t)addr = value;
}

uint32_t board_gpio_read(void)
{
    return *(volatile uint32_t *)(uintptr_t)BOARD_GPIO_IN;
}

void board_gpio_write(uint8_t gpio, bool high)
{
    write_reg(high ? BOARD_GPIO_OUT_W1TS : BOARD_GPIO_OUT_W1TC, BIT(gpio));
    board_after_call();
}

void board_gpio_safe(uint32_t mask)
{
    for (size_t i = 0; i < ARRAY_SIZE(pins); i++) {
        if ((mask & BIT(pins[i].gpio)) != 0) {
            board_gpio_write(pins[i].gpio, pins[i].safe_level != 0);
        }
    }
}

#ifdef CONFIG_SOC_SERIES_ESP32C3

static const struct device *const gpio_dev = DEVICE_DT_GET(DT_NODELABEL(gpio0));
static const struct device *const temp_dev = DEVICE_DT_GET(DT_NODELABEL(coretemp));
static const struct device *const wdt_dev = DEVICE_DT_GET(DT_NODELABEL(wdt0));
static int wdt_channel;

int board_init(void)
{
    if (!device_is_ready(gpio_dev)) {
        return -ENODEV;
    }

    for (size_t i = 0; i < ARRAY_SIZE(pins); i++) {
        /* Input as well, so that GPIO_IN shows the real level */
        int ret = gpio_pin_configure(gpio_dev, pins[i].gpio,
            GPIO_INPUT | (pins[i].safe_level ? GPIO_OUTPUT_HIGH : GPIO_OUTPUT_LOW));

        if (ret != 0) {
            return ret;
        }
    }
    return 0;
}

void board_after_call(void)
{
}

int board_read_temp(int32_t *temp)
{
    struct sensor_value val;
    int ret;

    if (!device_is_ready(temp_dev)) {
        return -ENODEV;
    }
    ret = sensor_sample_fetch(temp_dev);
    if (ret == 0) {
        ret = sensor_channel_get(temp_dev, SENSOR_CHAN_DIE_TEMP, &val);
    }
    if (ret == 0) {
        *temp = val.val1;
    }
    return ret;
}

int board_watchdog_start(void)
{
    const struct wdt_timeout_cfg cfg = {
        .window.max = 500, /* the driver resets after the second timeout: 1 s */
        .flags = WDT_FLAG_RESET_SOC,
    };

    if (!device_is_ready(wdt_dev)) {
        return -ENODEV;
    }
    wdt_channel = wdt_install_timeout(wdt_dev, &cfg);
    return wdt_channel < 0 ? wdt_channel : wdt_setup(wdt_dev, 0);
}

void board_watchdog_feed(void)
{
    wdt_feed(wdt_dev, wdt_channel);
}

#else

volatile uint32_t board_sim_gpio[3];

int board_init(void)
{
    board_gpio_safe(UINT32_MAX);
    return 0;
}

void board_after_call(void)
{
    board_sim_gpio[2] = (board_sim_gpio[2] | board_sim_gpio[0]) & ~board_sim_gpio[1];
    board_sim_gpio[0] = 0;
    board_sim_gpio[1] = 0;
}

int board_read_temp(int32_t *temp)
{
    *temp = 25;
    return 0;
}

int board_watchdog_start(void)
{
    return 0;
}

void board_watchdog_feed(void)
{
}

#endif
