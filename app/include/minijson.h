/* Minimal JSON reader and writer. Plain C, no allocation. */
#ifndef MINIJSON_H
#define MINIJSON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* --- Reader: values are slices of the original text --- */

struct mj {
    const char *s; /* NULL: missing */
    size_t len;
};

/* The first value in the text */
struct mj mj_parse(const char *s, size_t len);
/* Member of an object, element of an array; missing if there is none */
struct mj mj_get(struct mj obj, const char *key);
struct mj mj_at(struct mj arr, size_t index);
bool mj_is_string(struct mj v);
/* Decodes a string to UTF-8. Returns the length, or -1 if v is not a string or
 * does not fit. out is always NUL-terminated.
 */
int mj_string(struct mj v, char *out, size_t cap);
/* Number, or a string containing one, rounded towards zero */
bool mj_int(struct mj v, int32_t *out);
/* true/false, 1/0, or a string containing one of them */
bool mj_bool(struct mj v, bool *out);

/* --- Writer --- */

struct mj_out {
    /* Called with each chunk; NULL only counts. Returns 0 or a negative error. */
    int (*write)(void *arg, const char *data, size_t len);
    void *arg;
    size_t total;
    int err;
    size_t used;
    char buf[128];
};

void mj_out_init(struct mj_out *o, int (*write)(void *, const char *, size_t), void *arg);
/* Text that is JSON already */
void mj_raw(struct mj_out *o, const char *s);
void mj_raw_n(struct mj_out *o, const char *s, size_t len);
/* Text inside a string, without the quotes */
void mj_text(struct mj_out *o, const char *s);
void mj_text_n(struct mj_out *o, const char *s, size_t len);
/* Complete string */
void mj_quoted(struct mj_out *o, const char *s);
/* Returns 0, or the first error */
int mj_out_finish(struct mj_out *o);

#endif
