#include "board.h"

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/watchdog.h>
#include <zephyr/sys/util.h>

#include "names.h"

/* --- Pins --- */

/* In the same order as pins[] */
#define SPEC(node) GPIO_DT_SPEC_GET(AGENT_DEVICE(node), gpios),
static const struct gpio_dt_spec specs[NUM_PINS] = { AGENT_PINS(SPEC) };

static int init_analog(void);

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
    return init_analog();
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

/* --- Analog inputs: only for read_analog_mv in assembly, devices.c uses the driver --- */

#if AGENT_NUM_ANALOG > 0
#include <zephyr/drivers/adc.h>
#include <zephyr/drivers/adc/voltage_divider.h>

#define CHECK_ANALOG(node)                                                                        \
    BUILD_ASSERT((PINS_MASK & BIT(PORT_ADC_GPIO(DT_IO_CHANNELS_INPUT(AGENT_DEVICE(node))))) == 0,               \
        "agent: the GPIO of " AGENT_NAME(node) " is used as a pin as well");
AGENT_ANALOG(CHECK_ANALOG)

/* PORT_ADC_GPIO() only knows the channel */
#define ANALOG_ADC(node) DT_DEP_ORD(DT_IO_CHANNELS_CTLR(AGENT_DEVICE(node)))
#define OR_ADC(node)  | ANALOG_ADC(node)
#define AND_ADC(node) & ANALOG_ADC(node)
BUILD_ASSERT((0 AGENT_ANALOG(OR_ADC)) == (-1 AGENT_ANALOG(AND_ADC)),
    "agent: all analog channels must be of the same ADC");

#define ANALOG_SPEC(node) VOLTAGE_DIVIDER_DT_SPEC_GET(AGENT_DEVICE(node)),
static const struct voltage_divider_dt_spec analog[] = { AGENT_ANALOG(ANALOG_SPEC) };

static int init_analog(void)
{
    for (size_t i = 0; i < ARRAY_SIZE(analog); i++) {
        int ret = adc_is_ready_dt(&analog[i].port) ? adc_channel_setup_dt(&analog[i].port) : -ENODEV;

        if (ret != 0) {
            return ret;
        }
    }
    return 0;
}

static int read_analog(const struct voltage_divider_dt_spec *divider, int32_t *mv)
{
    const struct adc_dt_spec *spec = &divider->port;
    uint16_t raw;
    struct adc_sequence sequence = { .buffer = &raw, .buffer_size = sizeof(raw) };
    int ret = adc_sequence_init_dt(spec, &sequence);

    ret = ret != 0 ? ret : adc_read_dt(spec, &sequence);
    if (ret == 0) {
        *mv = raw;
        ret = adc_raw_to_millivolts_dt(spec, mv);
        /* The voltage before the resistors; does nothing without full-ohms */
        voltage_divider_scale_dt(divider, mv);
    }
    return ret;
}

int32_t board_sample_analog(uint8_t gpio)
{
    for (size_t i = 0; i < ARRAY_SIZE(analog); i++) {
        if (PORT_ADC_GPIO(analog[i].port.channel_id) == gpio) {
            int32_t mv = 0;
            int ret = read_analog(&analog[i], &mv);

            return ret != 0 ? ret : mv;
        }
    }
    return -ENOENT;
}

#ifdef CONFIG_ADC_EMUL
#include <string.h>

#include <zephyr/drivers/adc/adc_emul.h>

bool board_simulate_analog(const char *name, int32_t mv)
{
#define ANALOG_NAME(node) AGENT_NAME(node),
    static const char *const names[] = { AGENT_ANALOG(ANALOG_NAME) };

    for (size_t i = 0; i < ARRAY_SIZE(names); i++) {
        if (strcmp(names[i], name) == 0) {
            return adc_emul_const_value_set(analog[i].port.dev, analog[i].port.channel_id, (uint32_t)mv) == 0;
        }
    }
    return false;
}
#endif

#else

static int init_analog(void)
{
    return 0;
}

#endif

/* --- Watchdog --- */

#if defined(CONFIG_WATCHDOG) && DT_NODE_HAS_STATUS(DT_ALIAS(watchdog0), okay)

static const struct device *const wdt_dev = DEVICE_DT_GET(DT_ALIAS(watchdog0));
static int wdt_channel;

void board_watchdog_feed(void)
{
    wdt_feed(wdt_dev, wdt_channel);
}

/* On the work queue: if something of a higher priority hangs, such as a function, this does not run */
static void feed(struct k_work *work)
{
    board_watchdog_feed();
    k_work_schedule(k_work_delayable_from_work(work), K_MSEC(100));
}
static K_WORK_DELAYABLE_DEFINE(feed_work, feed);

int board_watchdog_start(void)
{
    const struct wdt_timeout_cfg cfg = {
        .window.max = 500, /* the driver of the ESP32 resets after the second timeout: 1 s */
        .flags = WDT_FLAG_RESET_SOC,
    };
    int ret;

    if (!device_is_ready(wdt_dev)) {
        return -ENODEV;
    }
    wdt_channel = wdt_install_timeout(wdt_dev, &cfg);
    ret = wdt_channel < 0 ? wdt_channel : wdt_setup(wdt_dev, 0);
    if (ret == 0) {
        k_work_schedule(&feed_work, K_NO_WAIT);
    }
    return ret;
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
