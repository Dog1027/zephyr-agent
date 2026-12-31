#include "inputs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "clock.h"
#include "devices.h"
#include "names.h"

enum { INPUT_TIME_MS, INPUT_CLOCK, INPUT_DEVICES };

int inputs_find(const char *name)
{
    int value = devices_find_value(name);

    if (value >= 0) {
        return INPUT_DEVICES + value;
    }
    if (strcmp(name, "time_ms") == 0) {
        return INPUT_TIME_MS;
    }
    if (strcmp(name, "clock") == 0) {
        return INPUT_CLOCK;
    }
    return -1;
}

bool inputs_read(int input, int64_t *milli)
{
    struct clock_time now;

    if (input >= INPUT_DEVICES) {
        return devices_read(input - INPUT_DEVICES, milli) == 0;
    }
    if (input == INPUT_CLOCK) {
        *milli = clock_get(&now) ? (int64_t)now.minute * MILLI : -1;
        return *milli >= 0;
    }
    *milli = k_uptime_get() * MILLI;
    return true;
}

void inputs_names(char *buf, size_t cap)
{
    size_t n = (size_t)snprintf(buf, cap, " clock");

    for (int i = devices_next_value(-1); i >= 0 && n < cap; i = devices_next_value(i)) {
        char name[DEVICES_MAX_VALUE_NAME + 1];

        devices_value_name(i, name, sizeof(name));
        n += (size_t)snprintf(buf + n, cap - n, " %s", name);
    }
}

bool inputs_parse_arg(const char *word, struct input_arg *arg)
{
    const struct pin *pin = names_find_pin(word);
    int input = pin == NULL ? inputs_find(word) : -1;
    char *end;
    long long value = strtoll(word, &end, strncasecmp(word, "0x", 2) == 0 ? 16 : 10);

    arg->is_input = input >= 0;
    arg->value = input >= 0 ? input : pin != NULL ? pin->gpio : (int32_t)value;
    return pin != NULL || input >= 0 || (end != word && *end == '\0' && value >= INT32_MIN && value <= UINT32_MAX);
}

bool inputs_read_arg(const struct input_arg *arg, int32_t *value)
{
    int64_t milli;

    if (!arg->is_input) {
        *value = arg->value;
        return true;
    }
    if (!inputs_read(arg->value, &milli)) {
        return false;
    }
    *value = (int32_t)((milli + (milli < 0 ? -MILLI / 2 : MILLI / 2)) / MILLI);
    return true;
}
