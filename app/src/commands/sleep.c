#include <errno.h>
#include <stdlib.h>

#include <zephyr/kernel.h>

#include "commands.h"
#include "console.h"

#define MAX_SECONDS 60

/* "2", "0.5" or "0.5s" in ms, -1 if it is something else */
static int32_t parse_seconds(const char *s)
{
    char *end;
    int32_t ms;

    if (*s < '0' || *s > '9') {
        return -1;
    }
    ms = (int32_t)MIN(strtoul(s, &end, 10), MAX_SECONDS + 1) * 1000;
    if (*end == '.') {
        end++;
        for (int32_t digit = 100; *end >= '0' && *end <= '9'; digit /= 10) {
            ms += (*end++ - '0') * digit;
        }
    }
    if (*end == 's') {
        end++;
    }
    return *end == '\0' ? ms : -1;
}

static int cmd_sleep(const struct shell *sh, size_t argc, char **argv)
{
    int32_t ms = parse_seconds(argv[1]);
    int64_t end = k_uptime_get() + ms;

    if (ms < 0 || ms > MAX_SECONDS * 1000) {
        shell_print(sh, "error: '%s' must be a number of seconds up to %d", argv[1], MAX_SECONDS);
        return -EINVAL;
    }
    while (k_uptime_get() < end) {
        if (console_cancelled()) {
            shell_print(sh, "The user stopped it.");
            return -ECANCELED;
        }
        k_msleep((int32_t)CLAMP(end - k_uptime_get(), 1, 50));
    }
    shell_print(sh, "ok: waited %d ms", (int)ms);
    return 0;
}
SHELL_CMD_ARG_REGISTER(sleep, NULL, "sleep SECONDS - wait, up to 60 seconds", cmd_sleep, 2, 0);
