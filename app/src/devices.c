#include "devices.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>

#include "board.h"

#define MAX_AGE_MS 1000
#define MAX_FAILS  3

/* Zephyr's channels as in enum sensor_channel. Those with several numbers at once are missing: their
 * parts have channels of their own. The names are those of its command sensor.
 */
static const struct channel {
    const char *name;
    const char *unit;
} channels[SENSOR_CHAN_ALL] = {
    [SENSOR_CHAN_ACCEL_X] = { "accel_x", "m/s^2" },
    [SENSOR_CHAN_ACCEL_Y] = { "accel_y", "m/s^2" },
    [SENSOR_CHAN_ACCEL_Z] = { "accel_z", "m/s^2" },
    [SENSOR_CHAN_GYRO_X] = { "gyro_x", "rad/s" },
    [SENSOR_CHAN_GYRO_Y] = { "gyro_y", "rad/s" },
    [SENSOR_CHAN_GYRO_Z] = { "gyro_z", "rad/s" },
    [SENSOR_CHAN_MAGN_X] = { "magn_x", "gauss" },
    [SENSOR_CHAN_MAGN_Y] = { "magn_y", "gauss" },
    [SENSOR_CHAN_MAGN_Z] = { "magn_z", "gauss" },
    [SENSOR_CHAN_DIE_TEMP] = { "die_temp", "degrees C" },
    [SENSOR_CHAN_AMBIENT_TEMP] = { "ambient_temp", "degrees C" },
    [SENSOR_CHAN_PRESS] = { "press", "kPa" },
    [SENSOR_CHAN_PROX] = { "prox", "" },
    [SENSOR_CHAN_HUMIDITY] = { "humidity", "%" },
    [SENSOR_CHAN_AMBIENT_LIGHT] = { "ambient_light", "lux" },
    [SENSOR_CHAN_LIGHT] = { "light", "lux" },
    [SENSOR_CHAN_IR] = { "ir", "lux" },
    [SENSOR_CHAN_RED] = { "red", "lux" },
    [SENSOR_CHAN_GREEN] = { "green", "lux" },
    [SENSOR_CHAN_BLUE] = { "blue", "lux" },
    [SENSOR_CHAN_ALTITUDE] = { "altitude", "m" },
    [SENSOR_CHAN_PM_1_0_CF] = { "pm_1_0_cf", "ug/m^3" },
    [SENSOR_CHAN_PM_2_5_CF] = { "pm_2_5_cf", "ug/m^3" },
    [SENSOR_CHAN_PM_10_CF] = { "pm_10_cf", "ug/m^3" },
    [SENSOR_CHAN_PM_1_0] = { "pm_1_0", "ug/m^3" },
    [SENSOR_CHAN_PM_2_5] = { "pm_2_5", "ug/m^3" },
    [SENSOR_CHAN_PM_10] = { "pm_10", "ug/m^3" },
    [SENSOR_CHAN_PM_0_3_COUNT] = { "pm_0_3_count", "per 0.1 l" },
    [SENSOR_CHAN_PM_0_5_COUNT] = { "pm_0_5_count", "per 0.1 l" },
    [SENSOR_CHAN_PM_1_0_COUNT] = { "pm_1_0_count", "per 0.1 l" },
    [SENSOR_CHAN_PM_2_5_COUNT] = { "pm_2_5_count", "per 0.1 l" },
    [SENSOR_CHAN_PM_5_COUNT] = { "pm_5_0_count", "per 0.1 l" },
    [SENSOR_CHAN_PM_10_COUNT] = { "pm_10_count", "per 0.1 l" },
    [SENSOR_CHAN_DISTANCE] = { "distance", "m" },
    [SENSOR_CHAN_CO2] = { "co2", "ppm" },
    [SENSOR_CHAN_O2] = { "o2", "ppm" },
    [SENSOR_CHAN_VOC] = { "voc", "ppb" },
    [SENSOR_CHAN_GAS_RES] = { "gas_resistance", "ohm" },
    [SENSOR_CHAN_FLOW_RATE] = { "flow_rate", "l/min" },
    [SENSOR_CHAN_VOLUME] = { "volume", "l" },
    [SENSOR_CHAN_VOLTAGE] = { "voltage", "V" },
    [SENSOR_CHAN_VSHUNT] = { "vshunt", "mV" },
    [SENSOR_CHAN_CURRENT] = { "current", "A" },
    [SENSOR_CHAN_POWER] = { "power", "W" },
    [SENSOR_CHAN_RESISTANCE] = { "resistance", "ohm" },
    [SENSOR_CHAN_ROTATION] = { "rotation", "degrees" },
    [SENSOR_CHAN_POS_DX] = { "pos_dx", "points" },
    [SENSOR_CHAN_POS_DY] = { "pos_dy", "points" },
    [SENSOR_CHAN_POS_DZ] = { "pos_dz", "points" },
    [SENSOR_CHAN_RPM] = { "rpm", "rpm" },
    [SENSOR_CHAN_FREQUENCY] = { "frequency", "Hz" },
    [SENSOR_CHAN_GAUGE_VOLTAGE] = { "gauge_voltage", "V" },
    [SENSOR_CHAN_GAUGE_AVG_CURRENT] = { "gauge_avg_current", "A" },
    [SENSOR_CHAN_GAUGE_TEMP] = { "gauge_temp", "degrees C" },
    [SENSOR_CHAN_GAUGE_STATE_OF_CHARGE] = { "gauge_state_of_charge", "%" },
    [SENSOR_CHAN_GAUGE_FULL_CHARGE_CAPACITY] = { "gauge_full_cap", "mAh" },
    [SENSOR_CHAN_GAUGE_REMAINING_CHARGE_CAPACITY] = { "gauge_remaining_cap", "mAh" },
    [SENSOR_CHAN_GAUGE_AVG_POWER] = { "gauge_avg_power", "mW" },
    [SENSOR_CHAN_GAUGE_STATE_OF_HEALTH] = { "gauge_state_of_health", "%" },
    [SENSOR_CHAN_GAUGE_TIME_TO_EMPTY] = { "gauge_time_to_empty", "min" },
    [SENSOR_CHAN_GAUGE_TIME_TO_FULL] = { "gauge_time_to_full", "min" },
    [SENSOR_CHAN_GAUGE_CYCLE_COUNT] = { "gauge_cycle_count", "" },
    [SENSOR_CHAN_ENCODER_COUNT] = { "encoder_count", "" },
    [SENSOR_CHAN_ENCODER_REVOLUTIONS] = { "encoder_revolutions", "" },
};
BUILD_ASSERT(SENSOR_CHAN_ALL <= 128, "DEVICES_NUM_VALUES is too small");

struct sensor {
    const char *name;
    const char *description;
    const struct device *dev;
    struct k_mutex lock; /* for the rest, and while it is read */
    int64_t next; /* not before that */
    int error; /* of the last time */
    uint8_t fails; /* in a row, up to MAX_FAILS */
    bool known; /* which channels it has. They do not change any more. */
    uint32_t has[DIV_ROUND_UP(SENSOR_CHAN_ALL, 32)]; /* bits are channels */
};

#define SENSOR(node)                                                                              \
    { .name = AGENT_NAME(node), .description = DT_PROP(node, description),                        \
        .dev = DEVICE_DT_GET(AGENT_DEVICE(node)), .fails = MAX_FAILS },
static struct sensor sensors[MAX(NUM_SENSORS, 1)] = { AGENT_SENSORS(SENSOR) };

/* --- What commands of Zephyr may use: their third word is the device --- */

struct target {
    const char *cmd;
    const struct device *dev;
    int32_t number; /* the fourth word, -1 if it can be anything */
    uint8_t pin; /* index, if there is a number */
};

/* The driver of gpio-leds counts all child nodes */
#define LED(node)                                                                                 \
    COND_CODE_1(AGENT_IS_INPUT_PIN(node), (), ({ "led", DEVICE_DT_GET(DT_PARENT(AGENT_DEVICE(node))),                     \
        DT_NODE_CHILD_IDX(AGENT_DEVICE(node)), PIN_INDEX(node) },))
#define GPIO(node)                                                                                \
    { "gpio", DEVICE_DT_GET(DT_GPIO_CTLR(AGENT_DEVICE(node), gpios)), PIN_GPIO(node), PIN_INDEX(node) },
static const struct target targets[] = {
    AGENT_PINS(LED)
#if DT_NODE_HAS_PROP(AGENT_NODE, gpio)
    AGENT_PINS(GPIO)
#endif
#if DT_NODE_HAS_PROP(AGENT_NODE, i2c)
    { "i2c", DEVICE_DT_GET(DT_PHANDLE(AGENT_NODE, i2c)), -1 },
#endif
    { "" }, /* never empty */
};

/* As in a command: i2c0 and not i2c@60004000 */
static void write_target(const struct target *t, char *buf, size_t cap)
{
    const struct device_dt_nodelabels *labels = device_get_dt_nodelabels(t->dev);
    const char *name = labels != NULL && labels->num_nodelabels > 0 ? labels->nodelabels[0] : t->dev->name;

    if (t->number >= 0) {
        snprintf(buf, cap, "%s %d", name, (int)t->number);
    }
    else {
        snprintf(buf, cap, "%s", name);
    }
}

bool devices_command_example(const char *cmd, char *buf, size_t cap)
{
    for (const struct target *t = targets; t->dev != NULL; t++) {
        if (strcmp(t->cmd, cmd) == 0) {
            write_target(t, buf, cap);
            return true;
        }
    }
    return false;
}

/* The commands that cannot switch anything on */
static bool is_safe(const char *subcommand, const char *value)
{
    static const char *const safe[] = { "off", "get_info", "get" };

    for (size_t i = 0; i < ARRAY_SIZE(safe); i++) {
        if (strcmp(subcommand, safe[i]) == 0) {
            return true;
        }
    }
    return strcmp(subcommand, "set") == 0 && strcmp(value, "0") == 0;
}

static bool is_help(const char *word)
{
    return word[0] == '\0' || strcmp(word, "-h") == 0 || strcmp(word, "--help") == 0;
}

bool devices_check_command(const char *line, uint32_t *gpios, char *error, size_t cap)
{
    char words[5][DEVICES_MAX_VALUE_NAME + 1] = { 0 };
    const struct device *dev;
    bool numbered = false;
    char *end;
    uint32_t number;
    size_t n;

    *gpios = 0;
    if (strpbrk(line, "\"'\\") != NULL) { /* the shell would remove them */
        snprintf(error, cap, "error: write this command without quotes and \\");
        return false;
    }
    for (size_t i = 0; i < ARRAY_SIZE(words); i++) {
        size_t len;

        line += strspn(line, " \t");
        len = strcspn(line, " \t");
        snprintf(words[i], sizeof(words[i]), "%.*s", (int)len, line);
        line += len;
    }
    if (is_help(words[1]) || is_help(words[2])) {
        return true;
    }
    /* As the commands do it, so that other names of the device and 0x1 are the same */
    dev = shell_device_get_binding(words[2]);
    number = strtoul(words[3], &end, 0);
    for (const struct target *t = targets; t->dev != NULL; t++) {
        if (strcmp(t->cmd, words[0]) != 0) {
            continue;
        }
        numbered = t->number >= 0;
        if (t->dev != dev) {
            continue;
        }
        if (t->number < 0 || is_help(words[3])) { /* without the number, the command only prints its help */
            return true;
        }
        if (*end == '\0' && number == (uint32_t)t->number) {
            if (pins[t->pin].input && strcmp(words[1], "get") != 0) {
                snprintf(error, cap, "error: %s is an input, only %s get is possible", pins[t->pin].name, words[0]);
                return false;
            }
            *gpios = is_safe(words[1], words[4]) ? 0 : BIT(pins[t->pin].gpio);
            return true;
        }
    }
    n = (size_t)snprintf(error, cap, "error: %s %s%s%s is not available, only", words[0], words[2],
        numbered ? " " : "", numbered ? words[3] : "");
    for (const struct target *t = targets; t->dev != NULL && n < cap; t++) {
        if (strcmp(t->cmd, words[0]) == 0) {
            char name[DEVICES_MAX_VALUE_NAME + 1];

            write_target(t, name, sizeof(name));
            n += (size_t)snprintf(error + n, cap - n, "%s %s", t > targets && strcmp(t[-1].cmd, t->cmd) == 0 ? "," : "", name);
        }
    }
    return false;
}

/* --- Sensors --- */

static bool has_channel(const struct sensor *s, size_t channel)
{
    return (s->has[channel / 32] & BIT(channel % 32)) != 0;
}

/* Asks for each channel once, after the first time that it could be read */
static void find_channels(struct sensor *s)
{
    struct sensor_value value;

    for (size_t i = 0; i < ARRAY_SIZE(channels); i++) {
        if (channels[i].name != NULL && sensor_channel_get(s->dev, (enum sensor_channel)i, &value) == 0) {
            s->has[i / 32] |= BIT(i % 32);
            s->known = true;
        }
    }
}

/* With the lock */
static void update(struct sensor *s)
{
    if (k_uptime_get() < s->next) {
        return;
    }
    s->error = !DEVICE_API_IS(sensor, s->dev) || !device_is_ready(s->dev) ? -ENODEV : sensor_sample_fetch(s->dev);
    if (s->error == 0) {
        s->fails = 0;
        if (!s->known) {
            find_channels(s);
        }
    }
    else if (s->fails < MAX_FAILS) {
        s->fails++;
    }
    s->next = k_uptime_get() + MAX_AGE_MS;
}

/* channel: SENSOR_CHAN_ALL only finds out which it has */
static int read_sensor(struct sensor *s, size_t channel, int64_t *milli)
{
    struct sensor_value value;
    int ret;

    k_mutex_lock(&s->lock, K_FOREVER);
    update(s);
    ret = s->fails < MAX_FAILS ? 0 : s->error;
    if (ret == 0 && channel < SENSOR_CHAN_ALL) {
        ret = has_channel(s, channel) ? sensor_channel_get(s->dev, (enum sensor_channel)channel, &value) : -ENOTSUP;
        if (ret == 0) {
            *milli = sensor_value_to_milli(&value);
        }
    }
    k_mutex_unlock(&s->lock);
    return ret;
}

/* --- Devices --- */

void devices_init(void)
{
    for (size_t i = 0; i < NUM_SENSORS; i++) {
        k_mutex_init(&sensors[i].lock);
#ifdef CONFIG_SENSOR_GENERIC_EMUL
        if (strcmp(sensors[i].name, "temp") == 0) {
            devices_simulate("temp.die_temp", 25 * MILLI);
        }
#endif
        if (!DEVICE_API_IS(sensor, sensors[i].dev)) {
            printk("agent: %s is neither a pin nor a sensor, so it cannot be used\n", sensors[i].name);
        }
        read_sensor(&sensors[i], SENSOR_CHAN_ALL, NULL); /* so that the names are known from the start */
    }
}

const char *devices_name(size_t i)
{
    return i < NUM_PINS ? pins[i].name : sensors[i - NUM_PINS].name;
}

const char *devices_description(size_t i)
{
    return i < NUM_PINS ? pins[i].description : sensors[i - NUM_PINS].description;
}

int devices_find(const char *name)
{
    for (size_t i = 0; i < NUM_DEVICES; i++) {
        if (strcmp(devices_name(i), name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

void devices_describe(size_t i, char *buf, size_t cap)
{
    size_t n;
    bool any = false;

    if (i < NUM_PINS) {
        const char *cmd = pins[i].input ? "gpio" : "led";
        char target[DEVICES_MAX_VALUE_NAME + 1] = "";

        for (const struct target *t = targets; t->dev != NULL; t++) {
            if (strcmp(t->cmd, cmd) == 0 && t->pin == i) {
                write_target(t, target, sizeof(target));
            }
        }
        if (pins[i].input) {
            snprintf(buf, cap, "Only for conditions, on or off, GPIO%u%s%s", pins[i].gpio,
                target[0] != '\0' ? ". Command: gpio get " : "", target);
        }
        else {
            snprintf(buf, cap, "For conditions and actions, on or off, GPIO%u. Commands: led on %s, led off %s%s",
                pins[i].gpio, target, target, pins[i].confirm ? ". The firmware asks the user before switching it on" : "");
        }
        return;
    }
    n = (size_t)snprintf(buf, cap, "Only for conditions, a number");
    read_sensor(&sensors[i - NUM_PINS], SENSOR_CHAN_ALL, NULL);
    for (int value = devices_next_value(-1); value >= 0; value = devices_next_value(value)) {
        char name[DEVICES_MAX_VALUE_NAME + 1];
        const char *unit = devices_value_unit(value);

        if (devices_of_value(value) != i || n >= cap) {
            continue;
        }
        devices_value_name(value, name, sizeof(name));
        n += (size_t)snprintf(buf + n, cap - n, "%s %s%s%s", any ? "," : ":", name, unit[0] != '\0' ? " in " : "", unit);
        any = true;
    }
    if (!any) {
        snprintf(buf, cap, "It does not answer now");
    }
}

/* --- Values: first the pins, then 128 for each sensor --- */

int devices_find_value(const char *name)
{
    const char *dot = strchr(name, '.');

    for (int i = 0; dot == NULL && i < NUM_PINS; i++) {
        if (strcmp(name, pins[i].name) == 0) {
            return i;
        }
    }
    for (int i = 0; dot != NULL && i < NUM_SENSORS; i++) {
        struct sensor *s = &sensors[i];
        size_t len = (size_t)(dot - name);

        if (strlen(s->name) != len || strncmp(s->name, name, len) != 0) {
            continue;
        }
        read_sensor(s, SENSOR_CHAN_ALL, NULL);
        for (size_t k = 0; k < ARRAY_SIZE(channels); k++) {
            if (channels[k].name != NULL && strcmp(channels[k].name, dot + 1) == 0) {
                return !s->known || has_channel(s, k) ? NUM_PINS + i * 128 + (int)k : -1;
            }
        }
    }
    return -1;
}

int devices_next_value(int previous)
{
    for (int i = previous + 1; i < DEVICES_NUM_VALUES; i++) {
        if (i < NUM_PINS || ((i - NUM_PINS) % 128 < SENSOR_CHAN_ALL
            && has_channel(&sensors[(i - NUM_PINS) / 128], (size_t)(i - NUM_PINS) % 128))) {
            return i;
        }
    }
    return -1;
}

void devices_value_name(int value, char *buf, size_t cap)
{
    if (value < NUM_PINS) {
        snprintf(buf, cap, "%s", pins[value].name);
    }
    else {
        snprintf(buf, cap, "%s.%s", sensors[(value - NUM_PINS) / 128].name, channels[(value - NUM_PINS) % 128].name);
    }
}

size_t devices_of_value(int value)
{
    return value < NUM_PINS ? (size_t)value : NUM_PINS + (size_t)(value - NUM_PINS) / 128;
}

const char *devices_value_unit(int value)
{
    return value < NUM_PINS ? "" : channels[(value - NUM_PINS) % 128].unit;
}

int devices_read(int value, int64_t *milli)
{
    if (value < NUM_PINS) {
        *milli = board_pin_is_on(pins[value].gpio) ? MILLI : 0;
        return 0;
    }
    return read_sensor(&sensors[(value - NUM_PINS) / 128], (size_t)(value - NUM_PINS) % 128, milli);
}

void devices_format(int64_t milli, char *buf, size_t cap)
{
    char digits[4];

    snprintf(digits, sizeof(digits), "%03d", (int)(llabs(milli) % MILLI));
    for (size_t n = 3; n > 0 && digits[n - 1] == '0'; n--) {
        digits[n - 1] = '\0';
    }
    snprintf(buf, cap, "%s%lld%s%s", milli < 0 ? "-" : "", llabs(milli) / MILLI, digits[0] != '\0' ? "." : "", digits);
}

#ifdef CONFIG_SENSOR_GENERIC_EMUL
#include <zephyr/drivers/emul_sensor.h>

bool devices_simulate(const char *name, int64_t milli)
{
#define SIMULATED(node)                                                                           \
    COND_CODE_1(DT_NODE_HAS_COMPAT(AGENT_DEVICE(node), zephyr_generic_emul_sensor),                                                    \
        (EMUL_DT_GET(AGENT_DEVICE(node))), (NULL)),
    static const struct emul *const emuls[] = { AGENT_SENSORS(SIMULATED) };
    const int8_t shift = 12;
    q31_t q = (q31_t)(milli * (1 << (31 - shift)) / MILLI);
    int value = devices_find_value(name);
    struct sensor *s;
    bool ok = false;

    if (value < NUM_PINS) {
        return false;
    }
    s = &sensors[(value - NUM_PINS) / 128];
    k_mutex_lock(&s->lock, K_FOREVER);
    if (emuls[s - sensors] != NULL) {
        ok = emul_sensor_backend_set_channel(emuls[s - sensors],
            (struct sensor_chan_spec){ .chan_type = (uint16_t)((value - NUM_PINS) % 128) }, &q, shift) == 0;
    }
#ifdef CONFIG_ADC_EMUL
    else {
        ok = board_simulate_analog(s->name, (int32_t)milli);
    }
#endif
    s->next = 0;
    k_mutex_unlock(&s->lock);
    return ok;
}
#endif
