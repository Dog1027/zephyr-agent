#include "clock.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#if defined(CONFIG_SNTP) && defined(CONFIG_WIFI)
#include <zephyr/net/sntp.h>

#include "chat_wifi.h"
#endif

#define DAY_MINUTES (24 * 60)

const char *const clock_weekdays[7] = { "mon", "tue", "wed", "thu", "fri", "sat", "sun" };

static struct k_spinlock lock;
static int64_t boot_seconds; /* time at uptime 0, UTC */
static bool known;
static int zone_minutes;
static bool has_zone;

void clock_set(int64_t seconds)
{
    k_spinlock_key_t key = k_spin_lock(&lock);

    boot_seconds = seconds - k_uptime_get() / 1000;
    known = true;
    k_spin_unlock(&lock, key);
}

bool clock_set_zone(const char *zone)
{
    char *end;
    int hours, minutes = 0;

    if (zone[0] == '\0') {
        has_zone = false;
        return true;
    }
    if (strncmp(zone, "UTC", 3) == 0 || strncmp(zone, "GMT", 3) == 0) {
        zone += 3;
    }
    hours = (int)strtol(zone, &end, 10);
    if (end == zone && zone[0] != '\0') {
        return false;
    }
    if (*end == ':') {
        minutes = (int)strtol(end + 1, &end, 10);
    }
    if (*end != '\0' || hours < -12 || hours > 14 || minutes < 0 || minutes > 59) {
        return false;
    }
    zone_minutes = hours * 60 + (zone[0] == '-' ? -minutes : minutes);
    has_zone = true;
    return true;
}

bool clock_get(struct clock_time *time)
{
    k_spinlock_key_t key = k_spin_lock(&lock);
    int64_t seconds = boot_seconds + k_uptime_get() / 1000;
    bool ok = known && has_zone;

    k_spin_unlock(&lock, key);
    time->minutes = seconds / 60 + zone_minutes;
    time->minute = (uint16_t)(time->minutes % DAY_MINUTES);
    time->weekday = (uint8_t)((time->minutes / DAY_MINUTES + 3) % 7); /* 1970 began on a Thursday */
    return ok;
}

void clock_format(char *buf, size_t cap)
{
    struct clock_time now;
    int64_t days, era, doe, yoe, doy, mp;

    if (!clock_get(&now)) {
        snprintf(buf, cap, !known ? "not known yet" : "not known: the user must set the time "
            "zone, for example /timezone +8");
        return;
    }
    /* Date from the number of days, with years that begin in March */
    days = now.minutes / DAY_MINUTES + 719468;
    era = days / 146097;
    doe = days - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    snprintf(buf, cap, "%d-%02d-%02d %02d:%02d %s", (int)(yoe + era * 400 + (mp >= 10)),
        (int)(mp < 10 ? mp + 3 : mp - 9),
        (int)(doy - (153 * mp + 2) / 5 + 1), now.minute / 60, now.minute % 60, clock_weekdays[now.weekday]);
}

void clock_format_short(char *buf, size_t cap)
{
    struct clock_time now;

    buf[0] = '\0';
    if (clock_get(&now)) {
        snprintf(buf, cap, "%02d:%02d ", now.minute / 60, now.minute % 60);
    }
}

int clock_parse(const char *s)
{
    char *end;
    long hours = strtol(s, &end, 10), minutes;

    if (s[0] < '0' || s[0] > '9' || *end != ':' || end[1] < '0' || end[1] > '5' || end[2] < '0' || end[2] > '9'
        || end[3] != '\0' || hours > 23) {
        return -1;
    }
    minutes = strtol(end + 1, NULL, 10);
    return (int)(hours * 60 + minutes);
}

/* --- Network --- */

#if defined(CONFIG_SNTP) && defined(CONFIG_WIFI)

#define SERVER      "pool.ntp.org"
#define TIMEOUT_MS  4000
#define RETRY       K_SECONDS(20)
#define REFRESH     K_HOURS(6)

static void fetch(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    while (true) {
        struct sntp_time time;

        if (chat_wifi_is_connected() && sntp_simple(SERVER, TIMEOUT_MS, &time) == 0) {
            clock_set((int64_t)time.seconds);
            k_sleep(REFRESH);
        }
        else {
            k_sleep(known ? RETRY : K_SECONDS(3));
        }
    }
}

static K_THREAD_STACK_DEFINE(stack, 2048);
static struct k_thread thread;

void clock_start(void)
{
    k_thread_create(&thread, stack, K_THREAD_STACK_SIZEOF(stack), fetch, NULL, NULL, NULL, K_PRIO_PREEMPT(9), 0,
        K_NO_WAIT);
    k_thread_name_set(&thread, "clock");
}

#else /* QEMU, hardware test */

void clock_start(void)
{
}

#endif
