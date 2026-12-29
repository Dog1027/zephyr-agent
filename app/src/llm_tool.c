#include "llm_tool.h"

#include <string.h>

#include "shell.h"

static const char description[] =
    "Runs a command in the shell of the board and returns its output. This is the only way to do "
    "something on the board. This is not Linux, there are only these commands, one per line:\n";

void llm_tool_describe(struct mj_out *out)
{
    mj_raw(out, "[{\"type\":\"function\",\"function\":{\"name\":\"shell\",\"description\":\"");
    mj_text(out, description);
    shell_describe(out);
    mj_raw(out, "\",\"parameters\":{\"type\":\"object\",\"properties\":{\"command\":{\"type\":\"string\","
                "\"description\":\"The command to run\"}},\"required\":[\"command\"]}}}]");
}

int llm_tool_command(struct mj call, char *out, size_t cap)
{
    struct mj arguments = mj_get(mj_get(call, "function"), "arguments");

    /* JSON inside a string. Decoding never makes it longer, so it can be done in place. */
    if (mj_is_string(arguments)) {
        int len = mj_string(arguments, out, cap);

        arguments = mj_parse(out, len > 0 ? (size_t)len : 0);
    }
    return mj_string(mj_get(arguments, "command"), out, cap);
}
