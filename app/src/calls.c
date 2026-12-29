#include "calls.h"

#include <zephyr/drivers/i2c.h>
#include <zephyr/sys/util.h>

#include "board.h"
#include "events.h"
#include "runtime.h"

/* The assembler has checked the pin */
static int32_t call_pin_set(const int32_t *a)
{
    board_pin_set((uint8_t)a[0], a[1] != 0);
    return 0;
}

static int32_t call_pin_get(const int32_t *a)
{
    return board_pin_is_on((uint8_t)a[0]);
}

static int32_t call_notify(const int32_t *a)
{
    events_add(EVENT_NOTIFY, runtime_running(), a[0]);
    return 0;
}

#ifdef BOARD_I2C

static const struct device *const i2c = DEVICE_DT_GET(BOARD_I2C);

/* The first byte is the highest */
static int32_t number(const uint8_t *data, int32_t n)
{
    int32_t value = 0;

    for (int32_t i = 0; i < n; i++) {
        value = (value << 8) | data[i];
    }
    return value;
}

static int32_t call_i2c_read(const int32_t *a)
{
    uint8_t reg = (uint8_t)a[1], data[3];

    if (a[2] < 1 || a[2] > (int32_t)sizeof(data)
        || i2c_write_read(i2c, (uint16_t)a[0], &reg, 1, data, (size_t)a[2]) != 0) {
        return -1;
    }
    return number(data, a[2]);
}

static int32_t call_i2c_direct_read(const int32_t *a)
{
    uint8_t data[32];

    if (a[2] < 1 || a[2] > 3 || a[1] < 0 || a[1] > (int32_t)sizeof(data) - a[2]
        || i2c_read(i2c, data, (uint32_t)(a[1] + a[2]), (uint16_t)a[0]) != 0) {
        return -1;
    }
    return number(data + a[1], a[2]);
}

static int32_t call_i2c_write(const int32_t *a)
{
    uint8_t data[4] = { (uint8_t)a[1] };

    if (a[3] < 0 || a[3] > (int32_t)sizeof(data) - 1) {
        return -1;
    }
    for (int32_t i = 0; i < a[3]; i++) {
        data[1 + i] = (uint8_t)(a[2] >> (8 * (a[3] - 1 - i)));
    }
    return i2c_write(i2c, data, (uint32_t)a[3] + 1, (uint16_t)a[0]) == 0 ? 0 : -1;
}

#endif

#define CALL(_name, _args, _flags, _help)                                                         \
    { .name = #_name, .num_args = (_args), .flags = (_flags), .help = (_help) },
const struct fasm_call calls[NUM_CALLS] = { CALLS(CALL) };

#define FUNCTION(_name, _args, _flags, _help) call_##_name,
static int32_t (*const functions[NUM_CALLS])(const int32_t *a) = { CALLS(FUNCTION) };

int32_t calls_dispatch(int32_t a0, int32_t a1, int32_t a2, int32_t a3, int32_t a4, int32_t a5,
    int32_t a6, uint32_t index)
{
    const int32_t a[] = { a0, a1, a2, a3, a4, a5, a6 };
    int32_t result = functions[index](a);

    /* An I2C bus with a short circuit blocks each call for 500 ms. The program still ends,
     * since it has no loops, so this is no reason to reset the chip.
     */
    board_watchdog_feed();
    return (calls[index].flags & FASM_CALL_NO_RESULT) != 0 ? a0 : result;
}
