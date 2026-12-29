#include <errno.h>
#include <string.h>

#include "commands.h"
#include "memory_store.h"

static int print_all(const struct shell *sh)
{
    size_t n = 0;

    for (size_t i = 0; i < MEMORY_MAX; i++) {
        const struct memory *m = memory_get(i);

        if (m != NULL) {
            shell_print(sh, "%s: %s", m->name, m->text);
            n++;
        }
    }
    if (n == 0) {
        shell_print(sh, "nothing is remembered");
    }
    return SHELL_CMD_HELP_PRINTED;
}

/* argv[1] is the rest of the line as it was written, so that the text may contain a single ' or " */
static int cmd_remember(const struct shell *sh, size_t argc, char **argv)
{
    struct memory forgotten;
    char *name, *text;
    size_t name_len, len;
    int ret;

    if (argc < 2) {
        return print_all(sh);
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
    ret = memory_add(name, text, &forgotten);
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
SHELL_CMD_ARG_REGISTER(remember, NULL, "remember", cmd_remember, 1, SHELL_OPT_ARG_RAW);

static int cmd_forget(const struct shell *sh, size_t argc, char **argv)
{
    int ret = memory_remove(argv[1]);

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
SHELL_CMD_ARG_REGISTER(forget, NULL, "forget", cmd_forget, 2, 0);
