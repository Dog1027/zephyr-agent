/* Assembles programs from stdin, separated by lines starting with "%%".
 * Prints one line per program:
 *   OK <name> <period> <gpio_used> <num_tests>/<result> <word> <word> ...
 *      result: pass, or t<test>c<call>r<ret>v<actual> of the first failure
 *   ERR <line> <code> <message>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rvsim.h"
#include "test_env.h"

static struct rvasm as;
static struct rvsim sim;

static void run(const char *src, size_t len)
{
    struct rvsim_failure f;
    enum rvasm_err err = rvasm_assemble(&as, &test_env, src, len);

    if (err != RVASM_OK) {
        printf("ERR %u %s %s\n", as.err_line, rvasm_err_name(err), as.err_msg);
        return;
    }
    printf("OK %s %u 0x%x %zu/", as.name, as.period_ms, as.gpio_used, as.num_tests);
    if (rvsim_test(&as, &test_env, &sim, &f)) {
        printf("pass");
    }
    else {
        printf("t%zuc%ur%dv%d", f.test, f.call, f.ret, (int)f.actual);
    }
    for (size_t i = 0; i < as.num_words; i++) {
        printf(" %08x", as.code[i]);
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
