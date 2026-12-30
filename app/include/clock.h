/* Date and time. Known after the time was fetched from the network, and local once the user has set
 * the time zone.
 */
#ifndef CLOCK_H
#define CLOCK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct clock_time {
    int64_t minutes; /* local, since 1970 */
    uint16_t minute; /* of the day */
    uint8_t weekday; /* 0 is Monday */
};

/* Seconds since 1970, UTC. For any thread. */
void clock_set(int64_t seconds);
/* Fetches the time from the network now and then, in a thread of its own. Not in QEMU. */
void clock_start(void);

/* False if it is not known, or the time zone is not */
bool clock_get(struct clock_time *time);

/* "2026-12-30 07:05 Wed", or why it is not known */
void clock_format(char *buf, size_t cap);
/* "07:05 ", or nothing */
void clock_format_short(char *buf, size_t cap);

/* "+8", "-3" or "+5:30". False if it is wrong. An empty text means that it is not known. */
bool clock_set_zone(const char *zone);

/* "7:05" or "07:05" in minutes, -1 if it is something else */
int clock_parse(const char *s);
extern const char *const clock_weekdays[7]; /* "mon" */

#endif
