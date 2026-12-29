/* The part of a rule after its name:
 *
 *   when temp -gt 40 and button on for 10 do pin led on; sleep 5; pin led off
 *   when temp -gt 60 do pin led on else when temp -gt 45 do pin led blink 200 else pin led off
 *   when temp -gt 40 do pin led on until temp -lt 35 for 5 do pin led off
 *   every 10 do pin led on; sleep 2; pin led off
 *   at 07:00,19:30 mon-fri do pin led on; sleep 30; pin led off
 *   after 10m do pin led off
 *
 * The loop of the runtime runs it step by step, so sleep holds nothing up.
 */
#ifndef TASK_H
#define TASK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fasm.h"

#define TASK_MAX_BRANCHES 6
#define TASK_MAX_TERMS    12
#define TASK_MAX_STEPS    24
#define TASK_MAX_TEXT     96 /* of all notifications */
#define TASK_MAX_CALLS    2
#define TASK_MAX_TIMES    4

/* What a condition can read: names_input() */
struct task_term {
    uint8_t input;
    uint8_t op;
    bool or_before; /* "and" binds more tightly */
    int32_t value;
};

enum task_action { TASK_PIN, TASK_TOGGLE, TASK_BLINK, TASK_SLEEP, TASK_NOTIFY, TASK_CALL };

struct task_step {
    uint8_t action; /* enum task_action */
    uint8_t gpio;
    bool on;
    uint32_t arg; /* ms, where the text starts, or index of the program */
};

struct task {
    enum task_kind { TASK_WHEN, TASK_UNTIL, TASK_EVERY, TASK_AT, TASK_AFTER } kind;
    /* For when: the first one that is true counts. The last one has no terms if there is an else.
     * For until: both in turn. For the others: one without terms.
     */
    struct {
        uint8_t first_term, num_terms;
        uint8_t first_step, num_steps;
        uint32_t for_ms;
    } branch[TASK_MAX_BRANCHES];
    uint8_t num_branches;
    struct task_term term[TASK_MAX_TERMS];
    struct task_step step[TASK_MAX_STEPS];
    char text[TASK_MAX_TEXT];
    uint32_t period_ms; /* every, after */
    uint16_t minute[TASK_MAX_TIMES]; /* at: of the day */
    uint8_t num_times;
    uint8_t days; /* at: bits are weekdays, 0 is Monday */
    bool once; /* at: ends after the first time */
    bool needs_clock;
    uint32_t gpio_used; /* bits are GPIO numbers */
    uint32_t vars_in; /* shared values, bits are indexes */
};

struct task_state {
    int8_t active; /* branch, TASK_START or TASK_NONE */
    uint8_t held; /* conditions that are true, bits are branches */
    uint32_t since[TASK_MAX_BRANCHES];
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

/* What the call actions want, in the order of their arg */
struct task_calls {
    struct task_call {
        char name[FASM_MAX_NAME + 1];
        int32_t args[7];
        uint8_t num_args;
    } call[TASK_MAX_CALLS];
    size_t num;
};

/* Returns false and a message for the LLM if it is wrong */
bool task_parse(struct task *task, struct task_calls *calls, const char *text, char *error, size_t cap);

/* now: uptime in ms, may overflow */
void task_init(const struct task *task, struct task_state *state, uint32_t now);

/* Call it often. False when it is finished, and never needs to be called again. */
bool task_run(const struct task *task, struct task_state *state, uint32_t now, const char *name);

#endif
