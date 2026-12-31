#include "minijson.h"

#include <string.h>

/* --- Reader --- */

static const char *skip_space(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) {
        p++;
    }
    return p;
}

/* p is at the opening quote. Returns the end of the string or NULL. */
static const char *skip_string(const char *p, const char *end)
{
    for (p++; p < end; p++) {
        if (*p == '\\') {
            p++;
        }
        else if (*p == '"') {
            return p + 1;
        }
    }
    return NULL;
}

/* Returns the end of the value at p or NULL. Nesting is only counted, so depth
 * does not cost stack.
 */
static const char *skip_value(const char *p, const char *end)
{
    size_t depth = 0;

    do {
        p = skip_space(p, end);
        if (p >= end) {
            return NULL;
        }
        switch (*p) {
        case '"':
            p = skip_string(p, end);
            if (p == NULL) {
                return NULL;
            }
            break;
        case '{':
        case '[':
            depth++;
            p++;
            break;
        case '}':
        case ']':
            if (depth == 0) {
                return NULL;
            }
            depth--;
            p++;
            break;
        case ',':
        case ':':
            if (depth == 0) {
                return NULL;
            }
            p++;
            break;
        default:
            while (p < end && strchr(" \t\r\n,:]}[{\"", *p) == NULL) {
                p++;
            }
            break;
        }
    } while (depth > 0);

    return p;
}

struct mj mj_parse(const char *s, size_t len)
{
    const char *end = s + len;
    const char *start = skip_space(s, end);
    const char *stop = skip_value(start, end);
    struct mj v = { NULL, 0 };

    if (stop != NULL && stop > start) {
        v.s = start;
        v.len = (size_t)(stop - start);
    }
    return v;
}

static bool key_equals(const char *s, size_t len, const char *key)
{
    /* s includes the quotes. Escaped keys do not occur in this API. */
    return len == strlen(key) + 2 && memcmp(s + 1, key, len - 2) == 0;
}

struct mj mj_get(struct mj obj, const char *key)
{
    const struct mj none = { NULL, 0 };
    const char *p, *end;

    if (obj.s == NULL || obj.len < 2 || obj.s[0] != '{') {
        return none;
    }

    p = obj.s + 1;
    end = obj.s + obj.len - 1;
    while (true) {
        const char *k = skip_space(p, end);
        const char *k_end;
        struct mj v;

        if (k >= end || *k != '"') {
            return none;
        }
        k_end = skip_string(k, end);
        if (k_end == NULL) {
            return none;
        }
        p = skip_space(k_end, end);
        if (p >= end || *p != ':') {
            return none;
        }
        v = mj_parse(p + 1, (size_t)(end - p - 1));
        if (v.s == NULL || key_equals(k, (size_t)(k_end - k), key)) {
            return v;
        }
        p = skip_space(v.s + v.len, end);
        if (p >= end || *p != ',') {
            return none;
        }
        p++;
    }
}

struct mj mj_at(struct mj arr, size_t index)
{
    const struct mj none = { NULL, 0 };
    const char *p, *end;

    if (arr.s == NULL || arr.len < 2 || arr.s[0] != '[') {
        return none;
    }

    p = arr.s + 1;
    end = arr.s + arr.len - 1;
    while (true) {
        struct mj v = mj_parse(p, (size_t)(end - p));

        if (v.s == NULL || index == 0) {
            return v;
        }
        index--;
        p = skip_space(v.s + v.len, end);
        if (p >= end || *p != ',') {
            return none;
        }
        p++;
    }
}

bool mj_is_string(struct mj v)
{
    return v.s != NULL && v.len >= 2 && v.s[0] == '"';
}

static int hex4(const char *p, const char *end, uint32_t *out)
{
    uint32_t v = 0;

    if (end - p < 4) {
        return -1;
    }
    for (int i = 0; i < 4; i++) {
        char c = p[i];

        v <<= 4;
        if (c >= '0' && c <= '9') {
            v |= (uint32_t)(c - '0');
        }
        else if ((c | 0x20) >= 'a' && (c | 0x20) <= 'f') {
            v |= (uint32_t)((c | 0x20) - 'a' + 10);
        }
        else {
            return -1;
        }
    }
    *out = v;
    return 0;
}

static size_t utf8_encode(uint32_t c, char *out)
{
    if (c < 0x80) {
        out[0] = (char)c;
        return 1;
    }
    if (c < 0x800) {
        out[0] = (char)(0xC0 | (c >> 6));
        out[1] = (char)(0x80 | (c & 0x3F));
        return 2;
    }
    if (c < 0x10000) {
        out[0] = (char)(0xE0 | (c >> 12));
        out[1] = (char)(0x80 | ((c >> 6) & 0x3F));
        out[2] = (char)(0x80 | (c & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (c >> 18));
    out[1] = (char)(0x80 | ((c >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((c >> 6) & 0x3F));
    out[3] = (char)(0x80 | (c & 0x3F));
    return 4;
}

int mj_string(struct mj v, char *out, size_t cap)
{
    const char *p, *end;
    size_t n = 0;

    out[0] = '\0';
    if (!mj_is_string(v)) {
        return -1;
    }

    p = v.s + 1;
    end = v.s + v.len - 1;
    while (p < end) {
        char c[4];
        size_t len = 1;

        c[0] = *p++;
        if (c[0] == '\\' && p < end) {
            char esc = *p++;
            uint32_t u, low;

            switch (esc) {
            case 'n': c[0] = '\n'; break;
            case 't': c[0] = '\t'; break;
            case 'r': c[0] = '\r'; break;
            case 'b': c[0] = '\b'; break;
            case 'f': c[0] = '\f'; break;
            case 'u':
                if (hex4(p, end, &u) != 0) {
                    out[0] = '\0';
                    return -1;
                }
                p += 4;
                if (u >= 0xD800 && u < 0xDC00 && end - p >= 6 && p[0] == '\\' && p[1] == 'u'
                    && hex4(p + 2, end, &low) == 0 && low >= 0xDC00 && low < 0xE000) {
                    u = 0x10000 + ((u - 0xD800) << 10) + (low - 0xDC00);
                    p += 6;
                }
                else if (u == 0 || (u >= 0xD800 && u < 0xE000)) {
                    u = 0xFFFD;
                }
                len = utf8_encode(u, c);
                break;
            default: c[0] = esc; break; /* \" \\ \/ */
            }
        }
        if (n + len >= cap) {
            out[0] = '\0';
            return -1;
        }
        memcpy(out + n, c, len);
        n += len;
    }
    out[n] = '\0';
    return (int)n;
}

/* Contents of a string, or the literal itself */
static struct mj bare(struct mj v)
{
    if (mj_is_string(v)) {
        v.s++;
        v.len -= 2;
    }
    return v;
}

bool mj_int(struct mj v, int32_t *out)
{
    struct mj b = bare(v);
    bool neg = false;
    int64_t n = 0;
    size_t i = 0;
    size_t digits = 0;

    if (b.s == NULL) {
        return false;
    }
    if (i < b.len && b.s[i] == '-') {
        neg = true;
        i++;
    }
    for (; i < b.len && b.s[i] >= '0' && b.s[i] <= '9'; i++, digits++) {
        n = n * 10 + (b.s[i] - '0');
        if (n > (int64_t)INT32_MAX + 1) {
            return false;
        }
    }
    if (i < b.len && b.s[i] == '.') {
        for (i++; i < b.len && b.s[i] >= '0' && b.s[i] <= '9'; i++) {
        }
    }
    n = neg ? -n : n;
    if (digits == 0 || i != b.len || n > INT32_MAX) {
        return false;
    }
    *out = (int32_t)n;
    return true;
}

static bool is(struct mj v, const char *s)
{
    return v.len == strlen(s) && memcmp(v.s, s, v.len) == 0;
}

bool mj_bool(struct mj v, bool *out)
{
    struct mj b = bare(v);

    if (b.s == NULL) {
        return false;
    }
    if (is(b, "true") || is(b, "1") || is(b, "on")) {
        *out = true;
        return true;
    }
    if (is(b, "false") || is(b, "0") || is(b, "off")) {
        *out = false;
        return true;
    }
    return false;
}

/* --- Writer --- */

void mj_out_init(struct mj_out *o, int (*write)(void *, const char *, size_t), void *arg)
{
    o->write = write;
    o->arg = arg;
    o->total = 0;
    o->err = 0;
    o->used = 0;
}

static void flush(struct mj_out *o)
{
    if (o->used > 0 && o->err == 0 && o->write != NULL) {
        o->err = o->write(o->arg, o->buf, o->used);
    }
    o->used = 0;
}

void mj_raw_n(struct mj_out *o, const char *s, size_t len)
{
    o->total += len;
    while (len > 0) {
        size_t n = sizeof(o->buf) - o->used;

        if (n > len) {
            n = len;
        }
        memcpy(o->buf + o->used, s, n);
        o->used += n;
        s += n;
        len -= n;
        if (o->used == sizeof(o->buf)) {
            flush(o);
        }
    }
}

void mj_raw(struct mj_out *o, const char *s)
{
    mj_raw_n(o, s, strlen(s));
}

void mj_text_n(struct mj_out *o, const char *s, size_t len)
{
    static const char hex[] = "0123456789abcdef";
    const char *end = s + len;

    while (s < end) {
        const char *plain = s;
        unsigned char c;

        while (s < end && (unsigned char)*s >= 0x20 && *s != '"' && *s != '\\' && *s != 0x7F) {
            s++;
        }
        mj_raw_n(o, plain, (size_t)(s - plain));
        if (s == end) {
            break;
        }

        c = (unsigned char)*s++;
        if (c == '\n') {
            mj_raw_n(o, "\\n", 2);
        }
        else if (c == '"' || c == '\\') {
            char esc[2] = { '\\', (char)c };

            mj_raw_n(o, esc, 2);
        }
        else {
            char esc[6] = { '\\', 'u', '0', '0', hex[c >> 4], hex[c & 0xF] };

            mj_raw_n(o, esc, 6);
        }
    }
}

void mj_text(struct mj_out *o, const char *s)
{
    mj_text_n(o, s, strlen(s));
}

void mj_quoted(struct mj_out *o, const char *s)
{
    mj_raw_n(o, "\"", 1);
    mj_text(o, s);
    mj_raw_n(o, "\"", 1);
}

int mj_out_finish(struct mj_out *o)
{
    flush(o);
    return o->err;
}
