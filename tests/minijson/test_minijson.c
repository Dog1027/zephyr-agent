/* Host tests for app/src/llm/minijson.c (build with ASan/UBSan): just test-json */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "minijson.h"

static int failures;

#define CHECK(c)                                                                                  \
    do {                                                                                          \
        if (!(c)) {                                                                               \
            printf("[FAIL] line %d: %s\n", __LINE__, #c);                                         \
            failures++;                                                                           \
        }                                                                                         \
    } while (0)

static struct mj parse(const char *s)
{
    return mj_parse(s, strlen(s));
}

static const char *str(struct mj v)
{
    static char buf[256];

    return mj_string(v, buf, sizeof(buf)) < 0 ? "<none>" : buf;
}

static int append(void *arg, const char *data, size_t len)
{
    strncat(arg, data, len);
    return 0;
}

static void test_read(void)
{
    struct mj r = parse(" { \"a\" : { \"b\" : [1, {\"x\":\"}]\"}, \"two\"] , \"c\":null },"
                        "\"a2\":-12, \"b\":true,\"s\":\"\\u4e2d\\n\\ud83d\\ude00\\/\",\"e\":[],"
                        "\"o\":{}, \"f\":2.9 } trailing");
    struct mj arr = mj_get(mj_get(r, "a"), "b");
    char small[4];
    int32_t n = 0;
    bool b = false;

    CHECK(strcmp(str(mj_get(mj_at(arr, 1), "x")), "}]") == 0);
    CHECK(strcmp(str(mj_at(arr, 2)), "two") == 0);
    CHECK(mj_at(arr, 3).s == NULL);
    CHECK(mj_int(mj_get(r, "a2"), &n) && n == -12);
    CHECK(mj_int(mj_get(r, "f"), &n) && n == 2);
    CHECK(mj_int(parse("\"55\""), &n) && n == 55);
    CHECK(!mj_int(parse("\"5x\""), &n) && !mj_int(parse("99999999999"), &n));
    CHECK(!mj_int(parse("null"), &n) && !mj_int(mj_get(r, "zz"), &n));
    CHECK(mj_bool(mj_get(r, "b"), &b) && b);
    CHECK(mj_bool(parse("\"false\""), &b) && !b);
    CHECK(strcmp(str(mj_get(r, "s")), "\xe4\xb8\xad\n\xf0\x9f\x98\x80/") == 0);
    CHECK(mj_string(mj_get(r, "s"), small, sizeof(small)) == -1 && small[0] == '\0');
    CHECK(mj_at(mj_get(r, "e"), 0).s == NULL && mj_get(mj_get(r, "o"), "a").s == NULL);
    CHECK(!mj_is_string(mj_get(mj_get(r, "a"), "c")));
    CHECK(parse("{\"a\":1").s == NULL && parse("").s == NULL && parse("\"abc").s == NULL);
}

static void test_write(void)
{
    static const char text[] = "\"q\" \\ \n\t\x01 \u4e2d\u6587";
    char buf[512] = "", back[64];
    struct mj_out out, count;

    mj_out_init(&out, append, buf);
    mj_raw(&out, "[");
    for (int i = 0; i < 10; i++) { /* longer than the internal buffer */
        mj_quoted(&out, text);
        mj_raw(&out, ",");
    }
    mj_raw(&out, "0]");
    CHECK(mj_out_finish(&out) == 0 && out.total == strlen(buf));
    CHECK(mj_string(mj_at(parse(buf), 9), back, sizeof(back)) > 0 && strcmp(back, text) == 0);

    mj_out_init(&count, NULL, NULL);
    mj_quoted(&count, text);
    mj_out_finish(&count);
    CHECK((count.total + 1) * 10 + 3 == out.total);
}

static void walk(struct mj v, int depth)
{
    char buf[32];
    int32_t n;
    bool b;

    if (v.s == NULL || depth > 6) {
        return;
    }
    mj_string(v, buf, sizeof(buf));
    mj_int(v, &n);
    mj_bool(v, &b);
    walk(mj_get(v, "a"), depth + 1);
    walk(mj_get(v, "b"), depth + 1);
    for (size_t i = 0; i < 3; i++) {
        walk(mj_at(v, i), depth + 1);
    }
}

static void fuzz(int iterations)
{
    static const char *const pieces[] = { "{", "}", "[", "]", ",", ":", "\"a\"", "\"b\"", "\"", "\\",
        "\\u12", "\\ud800\\udc00", "1", "-", "2147483648", "true", "null", " ", "\n", "x", "\xff" };

    srand(1);
    for (int i = 0; i < iterations; i++) {
        char text[512];
        size_t n = 0;
        char *exact;

        for (int k = rand() % 30; k > 0; k--) {
            const char *p = pieces[(size_t)rand() % (sizeof(pieces) / sizeof(pieces[0]))];

            memcpy(text + n, p, strlen(p));
            n += strlen(p);
        }
        exact = malloc(n ? n : 1);
        memcpy(exact, text, n);
        walk(mj_parse(exact, n), 0);
        free(exact);
    }
}

int main(void)
{
    test_read();
    test_write();
    fuzz(1000000);
    printf("[%s] minijson: reading, writing, 1000000 random inputs\n", failures ? "FAIL" : "PASS");
    return failures != 0;
}
