#include "board.h"

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/drivers/watchdog.h>
#include <zephyr/sys/util.h>

#include "names.h"

/* --- Pins --- */

static void write_reg(uint32_t addr, uint32_t value)
{
    *(volatile uint32_t *)(uintptr_t)addr = value;
}

int board_init(void)
{
#ifdef CONFIG_GPIO
#define SPEC(node) GPIO_DT_SPEC_GET(node, gpios),
    static const struct gpio_dt_spec specs[] = { DT_FOREACH_CHILD(AGENT_PINS, SPEC) };

    for (size_t i = 0; i < ARRAY_SIZE(specs); i++) {
        /* Input as well, so that GPIO_IN shows the real level */
        int ret = gpio_is_ready_dt(&specs[i])
            ? gpio_pin_configure_dt(&specs[i], GPIO_INPUT | GPIO_OUTPUT_INACTIVE)
            : -ENODEV;

        if (ret != 0) {
            return ret;
        }
    }
#endif
    board_gpio_safe(UINT32_MAX);
    return 0;
}

uint32_t board_gpio_read(void)
{
    return *(volatile uint32_t *)(uintptr_t)PORT_GPIO_IN;
}

void board_gpio_write(uint8_t gpio, bool high)
{
    write_reg(high ? PORT_GPIO_SET : PORT_GPIO_CLEAR, BIT(gpio));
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

void board_after_call(void)
{
#ifdef PORT_AFTER_WRITE
    PORT_AFTER_WRITE();
#endif
}

/* --- Temperature --- */

int board_read_temp(int32_t *temp)
{
#if defined(PORT_FIXED_TEMP)
    *temp = PORT_FIXED_TEMP;
    return 0;
#elif defined(CONFIG_SENSOR) && DT_NODE_HAS_STATUS(DT_ALIAS(die_temp0), okay)
    static const struct device *const dev = DEVICE_DT_GET(DT_ALIAS(die_temp0));
    struct sensor_value val;
    int ret;

    if (!device_is_ready(dev)) {
        return -ENODEV;
    }
    ret = sensor_sample_fetch(dev);
    if (ret == 0) {
        ret = sensor_channel_get(dev, SENSOR_CHAN_DIE_TEMP, &val);
    }
    if (ret == 0) {
        *temp = val.val1;
    }
    return ret;
#else
    ARG_UNUSED(temp);
    return -ENOTSUP;
#endif
}

/* --- Watchdog --- */

#if defined(CONFIG_WATCHDOG) && DT_NODE_HAS_STATUS(DT_ALIAS(watchdog0), okay)

static const struct device *const wdt_dev = DEVICE_DT_GET(DT_ALIAS(watchdog0));
static int wdt_channel;

int board_watchdog_start(void)
{
    const struct wdt_timeout_cfg cfg = {
        .window.max = 500, /* the driver of the ESP32 resets after the second timeout: 1 s */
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

int board_watchdog_start(void)
{
    return 0;
}

void board_watchdog_feed(void)
{
}

#endif
