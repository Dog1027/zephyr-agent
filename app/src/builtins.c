#include "builtins.h"

#include <zephyr/drivers/i2c.h>
#include <zephyr/sys/util.h>

#include "board.h"
#include "events.h"
#include "functions.h"

/* What runs now. Several can, if they wait for the hardware, but only one in each thread. */
static struct run {
    k_tid_t thread; /* NULL: none */
    const char *caller;
    uint32_t began; /* in cycles */
} runs[FUNCTIONS_SLOTS];

/* That of this thread. There always is one while a function runs. */
static const struct run *current(void)
{
    size_t i = 0;

    while (i < ARRAY_SIZE(runs) - 1 && runs[i].thread != k_current_get()) {
        i++;
    }
    return &runs[i];
}

void builtins_begin(uint8_t slot, const char *caller)
{
    runs[slot] = (struct run){ .thread = k_current_get(), .caller = caller, .began = k_cycle_get_32() };
}

void builtins_end(uint8_t slot)
{
    runs[slot].thread = NULL;
}

bool builtins_time_is_up(void)
{
    return k_cycle_get_32() - current()->began >= k_ms_to_cyc_floor32(BUILTINS_MAX_MS);
}

/* The assembler has checked the pin */
static int32_t builtin_set_pin(const int32_t *a)
{
    board_pin_set((uint8_t)a[0], a[1] != 0);
    return 0;
}

static int32_t builtin_read_pin(const int32_t *a)
{
    return board_pin_is_on((uint8_t)a[0]);
}

static int32_t builtin_notify_user(const int32_t *a)
{
    events_add(EVENT_NOTIFY, current()->caller, a[0]);
    return 0;
}

/* Not k_busy_wait(), so that the time from here on is exact */
static int32_t builtin_wait_us(const int32_t *a)
{
    uint32_t start = k_cycle_get_32();
    uint32_t end = MIN((uint32_t)MAX(a[0], 0), BUILTINS_MAX_MS * USEC_PER_MSEC);
    uint32_t cycles = k_us_to_cyc_floor32(end);

    while (k_cycle_get_32() - start < cycles && !builtins_time_is_up()) {
    }
    return 0;
}

static int32_t builtin_send_pulse_us(const int32_t *a)
{
    board_pin_set((uint8_t)a[0], a[1] != 0);
    builtin_wait_us(&a[2]);
    board_pin_set((uint8_t)a[0], a[1] == 0);
    return 0;
}

#if AGENT_NUM_ANALOG > 0
static int32_t builtin_read_analog_mv(const int32_t *a)
{
    int32_t mv = a[0] >= 0 && a[0] < 32 ? board_sample_analog((uint8_t)a[0]) : -1;

    return MAX(mv, -1);
}
#endif

static int32_t builtin_read_time_us(const int32_t *a)
{
    ARG_UNUSED(a);
    return (int32_t)(k_cyc_to_us_floor64(k_cycle_get_64()) & INT32_MAX);
}

/* Waits while the pin is on or off. False after the time. */
static bool wait_while(uint8_t gpio, bool on, uint32_t start, uint32_t cycles)
{
    while (board_pin_is_on(gpio) == on) {
        if (k_cycle_get_32() - start >= cycles || builtins_time_is_up()) {
            return false;
        }
    }
    return true;
}

/* Like pulseIn() of Arduino: a pulse that has already begun does not count */
static int32_t builtin_measure_pulse_us(const int32_t *a)
{
    uint8_t gpio = (uint8_t)a[0];
    bool on = a[1] != 0;
    uint32_t start = k_cycle_get_32(), begin;
    uint32_t cycles = k_us_to_cyc_floor32(CLAMP(a[2], 0, BUILTINS_MAX_MS * USEC_PER_MSEC));

    if (!wait_while(gpio, on, start, cycles) || !wait_while(gpio, !on, start, cycles)) {
        return -1;
    }
    begin = k_cycle_get_32();
    if (!wait_while(gpio, on, start, cycles)) {
        return -1;
    }
    return (int32_t)k_cyc_to_us_floor32(k_cycle_get_32() - begin);
}

#if AGENT_NUM_BUSES > 0

/* With a short circuit, the bus blocks each transfer for 500 ms. The function still ends, so this is
 * no reason to reset the chip.
 */
static bool transfer_ok(int ret)
{
    board_watchdog_feed();
    return ret == 0;
}

/* The first byte is the highest */
static int32_t number(const uint8_t *data, int32_t n)
{
    int32_t value = 0;

    for (int32_t i = 0; i < n; i++) {
        value = (value << 8) | data[i];
    }
    return value;
}

static int32_t read_register(const struct device *i2c, const int32_t *a)
{
    uint8_t reg = (uint8_t)a[1], data[3];

    if (a[2] < 1 || a[2] > (int32_t)sizeof(data)
        || !transfer_ok(i2c_write_read(i2c, (uint16_t)a[0], &reg, 1, data, (size_t)a[2]))) {
        return -1;
    }
    return number(data, a[2]);
}

static int32_t read_direct(const struct device *i2c, const int32_t *a)
{
    uint8_t data[32];

    if (a[2] < 1 || a[2] > 3 || a[1] < 0 || a[1] > (int32_t)sizeof(data) - a[2]
        || !transfer_ok(i2c_read(i2c, data, (uint32_t)(a[1] + a[2]), (uint16_t)a[0]))) {
        return -1;
    }
    return number(data + a[1], a[2]);
}

static int32_t write_register(const struct device *i2c, const int32_t *a)
{
    uint8_t data[4] = { (uint8_t)a[1] };

    if (a[3] < 0 || a[3] > (int32_t)sizeof(data) - 1) {
        return -1;
    }
    for (int32_t i = 0; i < a[3]; i++) {
        data[1 + i] = (uint8_t)(a[2] >> (8 * (a[3] - 1 - i)));
    }
    return transfer_ok(i2c_write(i2c, data, (uint32_t)a[3] + 1, (uint16_t)a[0])) ? 0 : -1;
}

#define BUS_FUNCTION(name, function, node)                                                        \
    static int32_t name(const int32_t *a)                                                         \
    {                                                                                             \
        return function(DEVICE_DT_GET(AGENT_DEVICE(node)), a);                                    \
    }
#define BUS_FUNCTIONS(node)                                                                       \
    BUILD_ASSERT(sizeof("read_" AGENT_NAME(node) "_direct") <= FASM_MAX_NAME + 1,                 \
        "agent: the name " AGENT_NAME(node) " is too long for a bus");                            \
    BUS_FUNCTION(_CONCAT(builtin_read_, AGENT_TOKEN(node)), read_register, node)                  \
    BUS_FUNCTION(_CONCAT(builtin_write_, AGENT_TOKEN(node)), write_register, node)                \
    BUS_FUNCTION(_CONCAT(_CONCAT(builtin_read_, AGENT_TOKEN(node)), _direct), read_direct, node)
AGENT_BUSES(BUS_FUNCTIONS)

#endif

#define BUILTIN(_name, _args, _flags, _help)                                                         \
    { .name = #_name, .num_args = (_args), .flags = (_flags), .help = (_help) },
const struct fasm_builtin builtins[NUM_BUILTINS] = { BUILTINS(BUILTIN) };

#define IMPLEMENTATION(_name, _args, _flags, _help) builtin_##_name,
static int32_t (*const implementations[NUM_BUILTINS])(const int32_t *a) = { BUILTINS(IMPLEMENTATION) };

int32_t builtins_dispatch(int32_t a0, int32_t a1, int32_t a2, int32_t a3, int32_t a4, int32_t a5,
    int32_t a6, uint32_t index)
{
    const int32_t a[] = { a0, a1, a2, a3, a4, a5, a6 };

    return implementations[index](a);
}
