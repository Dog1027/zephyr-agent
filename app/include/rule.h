/* The part of a rule after its name:
 *
 *   when temp.die_temp -gt 40 and button on for 10 do pin led on; sleep 5; pin led off
 *   when temp.die_temp -gt 60 do pin led on else when temp.die_temp -gt 45 do pin led blink 200 else pin led off
 *   when temp.die_temp -gt 40 do pin led on else when temp.die_temp -lt 35 for 5 do pin led off
 *   when measure_distance_cm -lt 20 do pin led on else pin led off
 *   every 10 do pin led on; sleep 2; pin led off
 *   at 07:00,19:30 mon-fri do pin led on; sleep 30; pin led off
 *   after 10m do pin led off
 *
 * Its thread runs it step by step, so it still checks its condition during a sleep.
 */
#ifndef RULE_H
#define RULE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "base.h"

#define RULE_MAX_BRANCHES 6
#define RULE_MAX_TERMS    12
#define RULE_MAX_STEPS    24
#define RULE_MAX_TEXT     96 /* of all notifications */
#define RULE_MAX_CALLS    2
#define RULE_MAX_TIMES    4
#define RULE_MAX_ARGS     7 /* of a function */

struct rule_term {
    bool is_call; /* the result of a function */
    uint16_t input; /* see runtime_find_input(), or index in struct rule_calls */
    uint8_t op;
    bool or_before; /* "and" binds more tightly */
    int64_t value; /* in thousandths */
};

enum rule_action { RULE_PIN, RULE_TOGGLE, RULE_BLINK, RULE_SLEEP, RULE_NOTIFY, RULE_CALL };

struct rule_step {
    uint8_t action; /* enum rule_action */
    uint8_t gpio;
    bool on;
    uint32_t arg; /* ms, where the text starts, or index in struct rule_calls */
};

struct rule {
    enum rule_kind { RULE_WHEN, RULE_EVERY, RULE_AT, RULE_AFTER } kind;
    /* For when: the first one that is true counts. The last one has no terms if there is an else.
     * For the others: one without terms.
     */
    struct {
        uint8_t first_term, num_terms;
        uint8_t first_step, num_steps;
        uint32_t for_ms;
    } branch[RULE_MAX_BRANCHES];
    uint8_t num_branches;
    struct rule_term term[RULE_MAX_TERMS];
    struct rule_step step[RULE_MAX_STEPS];
    char text[RULE_MAX_TEXT];
    uint32_t period_ms; /* every, after */
    uint16_t minute[RULE_MAX_TIMES]; /* at: of the day */
    uint8_t num_times;
    uint8_t days; /* at: bits are weekdays, 0 is Monday */
    bool once; /* at: ends after the first time */
    bool needs_clock;
    uint32_t gpio_used; /* bits are GPIO numbers */
};

struct rule_state {
    int8_t active; /* branch, RULE_START or RULE_NONE */
    uint8_t held; /* conditions that are true, bits are branches */
    uint32_t since[RULE_MAX_BRANCHES];
    int64_t value[RULE_MAX_TERMS]; /* what the conditions read in this round */
    uint32_t next; /* every, after */
    bool over; /* at ... once */
    int64_t last_minute; /* at: the last time that it looked */
    /* The actions that are running */
    uint8_t step, end;
    bool sleeping;
    uint32_t wake;
    /* A pin that blinks until the next actions */
    bool blinking, blink_on;
    uint8_t blink_gpio;
    uint32_t blink_ms, blink_next;
};

/* The functions that a rule uses: each call action has its own, conditions share those with the same name */
struct rule_calls {
    struct rule_call {
        char name[APP_MAX_NAME + 1];
        bool is_value; /* for conditions */
        struct rule_arg {
            bool is_input;
            int32_t value; /* or see runtime_find_input() */
        } arg[RULE_MAX_ARGS];
        uint8_t num_args;
    } call[RULE_MAX_CALLS];
    size_t num;
};

/* A number, decimal or hexadecimal with 0x, the name of a pin for its GPIO, or an input such as temp.die_temp.
 * False if it is something else.
 */
bool rule_parse_arg(const char *word, struct rule_arg *arg);

/* Returns false and a message for the LLM if it is wrong */
bool rule_parse(struct rule *rule, struct rule_calls *calls, const char *text, char *error, size_t cap);

/* now: uptime in ms, may overflow */
void rule_state_init(const struct rule *rule, struct rule_state *state, uint32_t now);

/* Reads what the conditions need. False if something has no value: then rule_run() must not be called. */
bool rule_read(const struct rule *rule, struct rule_state *state);

/* Call it often, after rule_read(). False when it is finished, and never needs to be called again. */
bool rule_run(const struct rule *rule, struct rule_state *state, uint32_t now, const char *name);

#endif
