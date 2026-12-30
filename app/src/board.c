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

/* --- Analog inputs --- */

#ifdef BOARD_ANALOG
#include <zephyr/drivers/adc.h>
#include <zephyr/drivers/adc/voltage_divider.h>

#define NUM_SAMPLES 16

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

/* Index in analog[] */
#define ANALOG_INDEX(node) _CONCAT(ANALOG_INDEX_, AGENT_TOKEN(node))
#define ANALOG_INDEX_ITEM(node) ANALOG_INDEX(node),
enum { AGENT_ANALOG(ANALOG_INDEX_ITEM) };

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

static int read_analog(const struct voltage_divider_dt_spec *divider, size_t samples, int32_t *mv)
{
    const struct adc_dt_spec *spec = &divider->port;
    uint32_t sum = 0;
    uint16_t raw;
    struct adc_sequence sequence = { .buffer = &raw, .buffer_size = sizeof(raw) };
    int ret = adc_sequence_init_dt(spec, &sequence);

    for (size_t i = 0; ret == 0 && i < samples; i++) {
        ret = adc_read_dt(spec, &sequence);
        sum += raw;
    }
    if (ret == 0) {
        *mv = (int32_t)(sum / samples);
        ret = adc_raw_to_millivolts_dt(spec, mv);
        /* The voltage before the resistors; does nothing without full-ohms */
        voltage_divider_scale_dt(divider, mv);
    }
    return ret;
}

#define DEFINE_ANALOG(node)                                                                       \
    int BOARD_READ(node)(int32_t *mv)                                                      \
    {                                                                                             \
        return read_analog(&analog[ANALOG_INDEX(node)], NUM_SAMPLES, mv);                    \
    }
AGENT_ANALOG(DEFINE_ANALOG)

int32_t board_sample_analog(uint8_t gpio)
{
    for (size_t i = 0; i < ARRAY_SIZE(analog); i++) {
        if (PORT_ADC_GPIO(analog[i].port.channel_id) == gpio) {
            int32_t mv = 0;
            int ret = read_analog(&analog[i], 1, &mv);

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

/* --- Sensors --- */

#ifdef BOARD_SENSORS
#include <zephyr/drivers/sensor.h>

#define SENSOR_PERIOD_MS 1000
#define SENSOR_MAX_FAILS 3 /* a single one may be a disturbance */

struct sensor_input {
    const struct device *dev;
    enum sensor_channel channel;
    int32_t scale;
    /* Most sensors need some time for each value, so not as often as the other inputs */
    int64_t next;
    int32_t value; /* the last good one */
    int ret;
    int fails; /* in a row */
};

static int read_sensor(struct sensor_input *s, int32_t *value)
{
    int64_t now = k_uptime_get();

    if (now >= s->next) {
        struct sensor_value v;

        int ret = device_is_ready(s->dev) ? sensor_sample_fetch(s->dev) : -ENODEV;

        s->next = now + SENSOR_PERIOD_MS;
        if (ret == 0) {
            ret = sensor_channel_get(s->dev, s->channel, &v);
        }
        if (ret == 0) {
            int64_t micro = sensor_value_to_micro(&v) * s->scale;

            s->value = (int32_t)((micro + (micro < 0 ? -500000 : 500000)) / 1000000);
            s->fails = 0;
            s->ret = 0;
        }
        else if (++s->fails >= SENSOR_MAX_FAILS) {
            s->ret = ret;
        }
    }
    *value = s->value;
    return s->ret;
}

#define DEFINE_SENSOR(node)                                                                       \
    int BOARD_READ(node)(int32_t *value)                                                   \
    {                                                                                             \
        static struct sensor_input input = {                                                      \
            .dev = DEVICE_DT_GET(AGENT_DEVICE(node)),                                       \
            .channel = _CONCAT(SENSOR_CHAN_, DT_STRING_UPPER_TOKEN(node, channel)),               \
            .scale = DT_PROP(node, scale),                                                        \
            .ret = -EAGAIN,                                                                       \
        };                                                                                        \
                                                                                                  \
        return read_sensor(&input, value);                                                        \
    }
AGENT_SENSORS(DEFINE_SENSOR)

#ifdef CONFIG_SENSOR_GENERIC_EMUL
#include <string.h>

#include <zephyr/drivers/emul_sensor.h>

bool board_simulate_sensor(const char *name, int32_t value)
{
#define SIMULATED_SENSOR(node)                                                                    \
    { AGENT_NAME(node), EMUL_DT_GET(AGENT_DEVICE(node)),            \
        _CONCAT(SENSOR_CHAN_, DT_STRING_UPPER_TOKEN(node, channel)) },
    static const struct {
        const char *name;
        const struct emul *emul;
        enum sensor_channel channel;
    } sensors[] = { AGENT_SENSORS(SIMULATED_SENSOR) };
    const int8_t shift = 12;
    q31_t q = value * (1 << (31 - shift));

    for (size_t i = 0; i < ARRAY_SIZE(sensors); i++) {
        if (strcmp(sensors[i].name, name) == 0) {
            return emul_sensor_backend_set_channel(sensors[i].emul,
                (struct sensor_chan_spec){ .chan_type = sensors[i].channel }, &q, shift) == 0;
        }
    }
    return false;
}
#endif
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
