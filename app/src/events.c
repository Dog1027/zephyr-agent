#include "events.h"
#include "runtime.h"

#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "clock.h"
#include "base.h"
#include "functions.h"
#include "rule.h"

#define MAX_EVENTS  8
#define SHOW_PERIOD 10000 /* ms */

/* One entry per rule, kind and text, so a rule that reports all the time fills neither the
 * screen nor the memory
 */
struct event {
    char rule[APP_MAX_NAME + 1]; /* empty: unused */
    enum event_kind kind;
    int32_t value; /* the last one */
    char text[RULE_MAX_TEXT]; /* of EVENT_TEXT */
    int64_t time;
    int64_t shown_at; /* 0: never */
    uint32_t to_show; /* how often since it was shown */
    uint32_t to_tell; /* how often since the LLM was told */
};

static struct event events[MAX_EVENTS];
static struct k_spinlock lock;

/* An existing entry, or the oldest one, preferably without news */
static struct event *entry_for(enum event_kind kind, const char *rule, const char *text)
{
    struct event *best = &events[0];

    for (size_t i = 0; i < ARRAY_SIZE(events); i++) {
        struct event *e = &events[i];
        bool news = e->to_show + e->to_tell > 0, best_news = best->to_show + best->to_tell > 0;

        if (e->kind == kind && strcmp(e->rule, rule) == 0 && strcmp(e->text, text) == 0) {
            return e;
        }
        if (news != best_news ? !news : e->time < best->time) {
            best = e;
        }
    }
    *best = (struct event){ .kind = kind };
    snprintf(best->rule, sizeof(best->rule), "%s", rule);
    snprintf(best->text, sizeof(best->text), "%s", text);
    return best;
}

static void add(enum event_kind kind, const char *rule, int32_t value, const char *text)
{
    k_spinlock_key_t key = k_spin_lock(&lock);
    struct event *e = entry_for(kind, rule, text);

    e->value = value;
    e->time = k_uptime_get();
    e->to_show++;
    e->to_tell++;
    k_spin_unlock(&lock, key);
}

void events_add(enum event_kind kind, const char *rule, int32_t value)
{
    add(kind, rule, value, "");
}

void events_add_text(const char *rule, const char *text)
{
    add(EVENT_TEXT, rule, 0, text);
}

void events_forget(const char *rule)
{
    k_spinlock_key_t key = k_spin_lock(&lock);

    for (size_t i = 0; i < ARRAY_SIZE(events); i++) {
        if (strcmp(events[i].rule, rule) == 0) {
            events[i].to_show = 0;
            events[i].shown_at = 0;
        }
    }
    k_spin_unlock(&lock, key);
}

static bool is_due(const struct event *e)
{
    return e->to_show > 0 && (e->shown_at == 0 || k_uptime_get() - e->shown_at >= SHOW_PERIOD);
}

bool events_pending(void)
{
    for (size_t i = 0; i < ARRAY_SIZE(events); i++) {
        if (is_due(&events[i])) {
            return true;
        }
    }
    return false;
}

/* Copies entry i and clears one of its counters. Returns false if there is nothing new. */
static bool take(size_t i, bool for_user, struct event *out)
{
    k_spinlock_key_t key = k_spin_lock(&lock);
    struct event *e = &events[i];
    bool news = for_user ? is_due(e) : e->to_tell > 0;

    *out = *e;
    if (news && for_user) {
        e->to_show = 0;
        e->shown_at = k_uptime_get();
    }
    else if (news) {
        e->to_tell = 0;
    }
    k_spin_unlock(&lock, key);
    return news;
}

void events_print(void)
{
    struct event e;
    char time[8];

    for (size_t i = 0; i < ARRAY_SIZE(events); i++) {
        if (!take(i, true, &e)) {
            continue;
        }
        clock_format_short(time, sizeof(time));
        printk("[notify] %s", time);
        if (e.kind == EVENT_STOPPED) {
            printk("%s kept failing and was stopped (", e.rule);
            if (e.value == FUNCTIONS_TIMEOUT) {
                printk("it ran too long)");
            }
            else {
                printk("error code %d)", (int)e.value);
            }
        }
        else if (e.kind == EVENT_TEXT) {
            printk("%s: %s", e.rule, e.text);
        }
        else {
            printk("%s: %d", e.rule, (int)e.value);
        }
        if (e.to_show > 1) {
            printk(" (%u times)", (unsigned int)e.to_show);
        }
        printk("\n");
    }
}

void events_describe(struct mj_out *out)
{
    char line[128];
    struct event e;

    for (size_t i = 0; i < ARRAY_SIZE(events); i++) {
        if (!take(i, false, &e)) {
            continue;
        }
        snprintf(line, sizeof(line), "\nnew: %s ", e.rule);
        mj_text(out, line);
        if (e.kind == EVENT_TEXT) {
            mj_text(out, "notified the user: ");
            mj_text(out, e.text);
            line[0] = '\0';
        }
        else {
            snprintf(line, sizeof(line), "%s %d",
                e.kind != EVENT_STOPPED ? "notified the user:"
                    : e.value == FUNCTIONS_TIMEOUT ? "was stopped because it ran too long, code"
                                                 : "was stopped after failures, last code",
                (int)e.value);
        }
        mj_text(out, line);
        snprintf(line, sizeof(line), ", %u times, the last %u s ago", (unsigned int)e.to_tell,
            (unsigned int)((k_uptime_get() - e.time) / 1000));
        mj_text(out, line);
    }
}
