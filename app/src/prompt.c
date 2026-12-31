#include "prompt.h"

#include <stdio.h>
#include <string.h>

#include <zephyr/sys/util.h>

#include "board.h"
#include "devices.h"
#include "memory_list.h"
#include "names.h"

/* The files in llm/prompt/, see CMakeLists.txt. {board}, {hardware} and {memory} in system.txt become what the functions below
 * write. The last two are whole lines. {functions:A|B} becomes A, or B without CONFIG_APP_ASSEMBLY.
 */
static const char system_text[] = {
#include "prompt/system.inc"
0 };
/* Before what is remembered, if there is something */
static const char memory_text[] = {
#include "prompt/memory.inc"
0 };

/* One line per name, in the same way for everything that is connected, no matter how */
static void write_item(struct mj_out *out, const char *name, const char *description, const char *kind)
{
    const char *const parts[] = { "- ", name, ": ", description, ". ", kind, "\n" };

    for (size_t i = 0; i < ARRAY_SIZE(parts); i++) {
        mj_text(out, parts[i]);
    }
}

static void write_hardware(struct mj_out *out)
{
    char kind[256];

    write_item(out, "clock", "time of the day", "Only for conditions, for example 18:30");
    for (size_t i = 0; i < NUM_DEVICES; i++) {
        devices_describe(i, kind, sizeof(kind));
        write_item(out, devices_name(i), devices_description(i), kind);
    }
}

static void write_memory(struct mj_out *out)
{
    bool first = true;

    for (size_t i = 0; i < MEMORY_MAX; i++) {
        const struct memory *m = memory_list_get(i);

        if (m == NULL) {
            continue;
        }
        if (first) {
            mj_text(out, memory_text);
            first = false;
        }
        mj_text(out, "- ");
        mj_text(out, m->name);
        mj_text(out, ": ");
        mj_text(out, m->text);
        mj_text(out, "\n");
    }
}

static void write_board(struct mj_out *out)
{
    mj_text(out, PORT_NAME);
}

/* s is at a mark {functions:A|B}: writes one of the two. Returns the length of the mark, 0 if it is none. */
static size_t write_choice(struct mj_out *out, const char *s)
{
    static const char mark[] = "{functions:";
    const char *with = s + sizeof(mark) - 1, *without, *end;

    if (strncmp(s, mark, sizeof(mark) - 1) != 0) {
        return 0;
    }
    without = strchr(with, '|');
    end = strchr(with, '}');
    if (without == NULL || end == NULL || without > end) {
        return 0;
    }
    if (IS_ENABLED(CONFIG_APP_ASSEMBLY)) {
        mj_text_n(out, with, (size_t)(without - with));
    }
    else {
        mj_text_n(out, without + 1, (size_t)(end - without - 1));
    }
    return (size_t)(end + 1 - s);
}

void prompt_write(struct mj_out *out)
{
    static const struct {
        const char *mark;
        void (*write)(struct mj_out *out);
    } marks[] = {
        { "{board}", write_board },
        { "{hardware}\n", write_hardware },
        { "{memory}\n", write_memory },
    };
    const char *start = system_text;
    const char *end = system_text + strlen(system_text);
    const char *s = start;

    while (end > start && end[-1] == '\n') {
        end--;
    }
    while (s < end) {
        size_t len = 0;

        if (strncmp(s, "{functions:", 11) == 0) {
            mj_text_n(out, start, (size_t)(s - start));
            len = write_choice(out, s);
            start = s + len;
        }
        for (size_t i = 0; i < ARRAY_SIZE(marks) && *s == '{' && len == 0; i++) {
            if (strncmp(s, marks[i].mark, strlen(marks[i].mark)) == 0) {
                len = strlen(marks[i].mark);
                mj_text_n(out, start, (size_t)(s - start));
                marks[i].write(out);
                start = s + len;
                break;
            }
        }
        s += len > 0 ? len : 1;
    }
    mj_text_n(out, start, (size_t)(end - start));
}
