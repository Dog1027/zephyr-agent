#include "board.h"

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/drivers/watchdog.h>
#include <zephyr/sys/util.h>

#include "names.h"

/* --- Pins --- */

/* In the same order as pins[] */
#define SPEC(node) GPIO_DT_SPEC_GET(node, gpios),
static const struct gpio_dt_spec specs[NUM_PINS] = { DT_FOREACH_CHILD(AGENT_PINS, SPEC) };

static const struct gpio_dt_spec *find_spec(uint8_t gpio, bool output)
{
    for (size_t i = 0; i < NUM_PINS; i++) {
        if (specs[i].pin == gpio && !(output && pins[i].input)) {
            return &specs[i];
        }
    }
    return NULL;
}

int board_init(void)
{
    for (size_t i = 0; i < NUM_PINS; i++) {
        /* Outputs as input as well, to read the real level */
        gpio_flags_t flags = pins[i].input ? GPIO_INPUT : GPIO_INPUT | GPIO_OUTPUT_INACTIVE;
        int ret = gpio_is_ready_dt(&specs[i]) ? gpio_pin_configure_dt(&specs[i], flags) : -ENODEV;

        if (ret != 0) {
            return ret;
        }
    }
    return 0;
}

void board_pin_set(uint8_t gpio, bool on)
{
    const struct gpio_dt_spec *spec = find_spec(gpio, true);

    if (spec != NULL) {
        gpio_pin_set_dt(spec, on);
    }
}

bool board_pin_is_on(uint8_t gpio)
{
    const struct gpio_dt_spec *spec = find_spec(gpio, false);

    return spec != NULL && gpio_pin_get_dt(spec) == 1;
}

void board_pins_off(uint32_t mask)
{
    for (size_t i = 0; i < NUM_PINS; i++) {
        if ((mask & BIT(specs[i].pin)) != 0) {
            board_pin_set(specs[i].pin, false);
        }
    }
}

#ifdef CONFIG_GPIO_EMUL
#include <zephyr/drivers/gpio/gpio_emul.h>

void board_simulate_input(uint8_t gpio, bool on)
{
    const struct gpio_dt_spec *spec = find_spec(gpio, false);

    if (spec != NULL) {
        gpio_emul_input_set_dt(spec, on != ((spec->dt_flags & GPIO_ACTIVE_LOW) != 0));
    }
}
#endif

/* --- Temperature --- */

#if defined(PORT_SIMULATED_TEMP)
static int32_t simulated_temp = PORT_SIMULATED_TEMP;

void board_simulate_temp(int32_t temp)
{
    simulated_temp = temp;
}
#endif

int board_read_temp(int32_t *temp)
{
#if defined(PORT_SIMULATED_TEMP)
    *temp = simulated_temp;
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
