#include <errno.h>
#include <string.h>

#include "commands.h"
#include "memory_list.h"

static void print_all(const struct shell *sh)
{
    size_t n = 0;

    for (size_t i = 0; i < MEMORY_MAX; i++) {
        const struct memory *m = memory_list_get(i);

        if (m != NULL) {
            shell_print(sh, "%s: %s", m->name, m->text);
            n++;
        }
    }
    if (n == 0) {
        shell_print(sh, "nothing is remembered");
    }
}

/* argv[1] is the rest of the line as it was written, so that the text may contain a single ' or " */
static int cmd_create(const struct shell *sh, size_t argc, char **argv)
{
    struct memory forgotten;
    char *name, *text;
    size_t name_len, len;
    int ret;

    if (argc < 2) {
        shell_help(sh);
        return -EINVAL;
    }
    name = argv[1] + strspn(argv[1], " \t");
    name_len = strcspn(name, " \t");
    text = name + name_len + strspn(name + name_len, " \t");
    name[name_len] = '\0';
    if (name_len > 1 && name[name_len - 1] == ':') { /* as in the list */
        name[--name_len] = '\0';
    }
    len = strlen(text);
    while (len > 0 && (text[len - 1] == ' ' || text[len - 1] == '\t')) {
        len--;
    }
    if (len >= 2 && (text[0] == '"' || text[0] == '\'') && text[len - 1] == text[0]) {
        text++;
        len -= 2;
    }
    text[len] = '\0';
    if (name_len == 0 || name_len > MEMORY_MAX_NAME || strpbrk(name, "\"'") != NULL) {
        shell_print(sh, "error: '%s' is not a name: start with one word of up to %d bytes, without quotes",
            name, MEMORY_MAX_NAME);
        return -EINVAL;
    }
    if (len == 0 || len > MEMORY_MAX_TEXT) {
        shell_print(sh, "error: the text after the name has %u bytes instead of 1 to %d. Nothing was saved",
            (unsigned int)len, MEMORY_MAX_TEXT);
        return -EINVAL;
    }
    ret = memory_list_add(name, text, &forgotten);
    if (ret != 0) {
        shell_print(sh, "error: cannot write to the flash (%d)", ret);
        return ret;
    }
    shell_print(sh, "ok: remembered %s: %s", name, text);
    if (forgotten.name[0] != '\0') {
        shell_print(sh, "Only %d fit, so the oldest was forgotten. Tell the user: %s: %s", MEMORY_MAX,
            forgotten.name, forgotten.text);
    }
    return 0;
}

static int cmd_rm(const struct shell *sh, size_t argc, char **argv)
{
    int ret = memory_list_remove(argv[1]);

    if (ret == -ENOENT) {
        shell_print(sh, "error: there is no %s. There is:", argv[1]);
        print_all(sh);
    }
    else if (ret != 0) {
        shell_print(sh, "error: cannot write to the flash (%d)", ret);
    }
    else {
        shell_print(sh, "ok: forgot %s", argv[1]);
    }
    return ret;
}

static int cmd_list(const struct shell *sh, size_t argc, char **argv)
{
    print_all(sh);
    return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(memory_commands,
    /* 1 is the command itself. With 2, the shell would split the text. */
    SHELL_CMD_ARG(create, NULL, "memory create NAME TEXT - only if the user asks you to remember something: keep TEXT "
        "for later conversations, in one line. Replaces what has the same NAME", cmd_create, 1, SHELL_OPT_ARG_RAW),
    SHELL_CMD_ARG(rm, NULL, "memory rm NAME - forget it", cmd_rm, 2, 0),
    SHELL_CMD_ARG(list, NULL, "memory list - everything that is remembered. The LLM is told it with every message", cmd_list, 1, 0),
    SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(memory, &memory_commands, "what the LLM remembers", NULL);
