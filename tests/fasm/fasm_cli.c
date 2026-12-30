/* Assembles functions from stdin, each followed by a line "%%", and simulates them.
 *
 * After the function, "%step temp=60 s0=1 x5" sets ctx fields and then calls the function
 * 5 times (default 1), 10 ms apart, or 100 ms from every=100 on. Values and pins are kept from step to step.
 *
 * Prints one line per function:
 *   OK <name> <gpio_used> <word> <word> ...|<step>|<step> ...
 *      step: <0 or number of fail> <led> <fan> <s0> <s1>, afterwards; with "count" also the
 *      number of pin changes and the microseconds of wait_us since the start, with "result" that of the last call
 *   ERR <line> <code> <message>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "isa.h"
#include "test_env.h"

static struct fasm as;
static struct fsim sim;
static uint32_t period_ms;

static uint32_t *field(const char *name)
{
    for (size_t i = 0; i < test_env.num_fields; i++) {
        if (strcmp(test_env.fields[i].name, name) == 0) {
            return &sim.ctx[test_env.fields[i].offset / 4];
        }
    }
    fprintf(stderr, "unknown field %s\n", name);
    exit(1);
}

static const char *pin(size_t i)
{
    return ((sim.pins_on >> test_env.pins[i].gpio) & 1) != 0 ? "on" : "off";
}

static void run_step(char *args)
{
    long calls = 1;
    bool count = false, result = false;
    int32_t ret = 0;

    for (char *arg = strtok(args, " "); arg != NULL; arg = strtok(NULL, " ")) {
        char *value = strchr(arg, '=');

        if (strcmp(arg, "count") == 0) {
            count = true;
            continue;
        }
        if (strcmp(arg, "result") == 0) {
            result = true;
            continue;
        }
        if (value == NULL) {
            calls = strtol(arg + 1, NULL, 10);
            continue;
        }
        *value = '\0';
        if (strcmp(arg, "a0") == 0 || strcmp(arg, "a1") == 0) {
            sim.args[arg[1] - '0'] = (int32_t)strtol(value + 1, NULL, 0);
            continue;
        }
        if (strcmp(arg, "every") == 0) {
            period_ms = (uint32_t)strtoul(value + 1, NULL, 10);
            continue;
        }
        *field(arg) = (uint32_t)strtol(value + 1, NULL, 0);
    }
    for (long i = 0; ret == 0 && i < calls; i++) {
        ret = isa_sim_call(&sim, &test_env, as.code, as.num_words);
        *field("time_ms") += period_ms;
    }
    printf("|%d %s %s %d %d", (int)ret, pin(1), pin(0), (int)*field("s0"), (int)*field("s1"));
    if (count) {
        printf(" %u %u", sim.pin_changes, sim.time_us);
    }
    if (result) {
        printf(" %d", (int)sim.result);
    }
}

static void run(char *src, size_t len)
{
    char *steps;
    enum fasm_err err;

    src[len] = '\0';
    steps = strstr(src, "\n%step ");
    err = fasm_assemble(&as, &test_env, src, steps != NULL ? (size_t)(steps - src) : len);
    if (err != FASM_OK) {
        printf("ERR %u %s %s\n", as.err_line, fasm_err_name(err), as.err_msg);
        return;
    }
    printf("OK %s 0x%x", as.name, as.gpio_used);
    for (size_t i = 0; i < as.num_words; i++) {
        printf(" %08x", as.code[i]);
    }
    fsim_init(&sim);
    period_ms = 10;
    while (steps != NULL) {
        char *line = steps + strlen("\n%step ");
        char *end = strchr(line, '\n');

        steps = strstr(line, "\n%step ");
        if (end != NULL) {
            *end = '\0';
        }
        run_step(line);
    }
    printf("\n");
}

int main(void)
{
    size_t cap = 1 << 16, len = 0, n;
    char *buf = malloc(cap);
    char *p, *sep;

    while ((n = fread(buf + len, 1, cap - len - 1, stdin)) > 0) {
        len += n;
        if (cap - len < 2) {
            cap *= 2;
            buf = realloc(buf, cap);
        }
    }
    buf[len] = '\0';

    for (p = buf; (sep = strstr(p, "%%\n")) != NULL; p = sep + 3) {
        run(p, (size_t)(sep - p));
    }
    free(buf);
    return 0;
}
