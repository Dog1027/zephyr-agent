/* What is done before and after the i2c commands of Zephyr, see struct command_hook. Zephyr takes
 * what is not a number for 0, and a negative number of bytes crashes it. LLMs misread the table of
 * scan and make mistakes when they convert bytes.
 */
#include "commands.h"

#ifdef BOARD_I2C
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/device.h>

#define MAX_DECIMAL 8 /* longer data is rarely numbers */

/* The first label in the devicetree: "i2c0" */
#define LABEL(label) STRINGIFY(label),
#define BUS_NAME GET_ARG_N(1, DT_FOREACH_NODELABEL(BOARD_I2C, LABEL))

const char command_note_i2c[] = "Example: i2c read " BUS_NAME " 50 40 2 reads 2 bytes from register 40 on of the device with "
    "the address 50. The only bus is " BUS_NAME ". All numbers are hexadecimal, with or without 0x.";

/* Hexadecimal, with or without 0x, as Zephyr reads it */
static bool is_hex(const char *s, uint32_t min, uint32_t max)
{
    char *end;
    unsigned long value = strtoul(s, &end, 16);

    return *s != '-' && *s != '+' && end != s && *end == '\0' && value >= min && value <= max;
}

static int fail(struct command_hook *hook, const char *s, const char *what)
{
    snprintf(hook->text, sizeof(hook->text), "error: '%.20s' is not %s", s, what);
    return -EINVAL;
}

int command_before_i2c(struct command_hook *hook)
{
    char **argv = hook->argv + 2; /* after i2c read */
    size_t argc = hook->argc - 2;
    const char *name = hook->argv[1];
    /* read BUS ADDR REG [COUNT], direct_read BUS ADDR [COUNT], write BUS ADDR REG [BYTE...] */
    size_t count = strcmp(name, "read") == 0 ? 3 : strcmp(name, "direct_read") == 0 ? 2 : SIZE_MAX;

    if (argc > 0 && shell_device_get_binding(argv[0]) != DEVICE_DT_GET(BOARD_I2C)) {
        return fail(hook, argv[0], "the bus. Its name comes first: " BUS_NAME);
    }
    if (strcmp(name, "speed") == 0) {
        return 0;
    }
    if (argc > 1 && !is_hex(argv[1], 0, 0x7F)) {
        return fail(hook, argv[1], "a 7-bit address: a hexadecimal number from 0 to 7f");
    }
    for (size_t i = 2; i < argc; i++) {
        if (i == count) {
            if (!is_hex(argv[i], 1, CONFIG_I2C_SHELL_BUFFER_SIZE)) {
                return fail(hook, argv[i], "a number of bytes: hexadecimal, from 1 to 20");
            }
        }
        else if (i == 2 ? !is_hex(argv[i], 0, UINT32_MAX) : !is_hex(argv[i], 0, 0xFF)) {
            return fail(hook, argv[i], i == 2 ? "a register: a hexadecimal number" :
                "one byte: a hexadecimal number from 0 to ff");
        }
    }
    return 0;
}

static void add(struct command_hook *hook, const char *format, ...)
{
    size_t len = strlen(hook->text);
    va_list args;

    va_start(args, format);
    vsnprintf(hook->text + len, sizeof(hook->text) - len, format, args);
    va_end(args);
}

/* "50: 50 -- -- ..." has an address wherever there is no -- */
void command_after_i2c_scan(struct command_hook *hook, const char *output)
{
    size_t n = 0;

    for (const char *line = strchr(output, '\n'); line != NULL; line = strchr(line + 1, '\n')) {
        size_t len = strcspn(line + 1, "\n") + 1;

        /* Three characters each: " 50" */
        for (size_t i = 4; len > 4 && line[3] == ':' && i + 2 < len; i += 3) {
            unsigned int address;

            if (isxdigit((unsigned char)line[i + 1]) && sscanf(line + i, " %2x", &address) == 1) {
                add(hook, "%s 0x%02x", n++ == 0 ? "addresses that answer:" : "", address);
            }
        }
    }
    if (n == 0) {
        add(hook, "no address answers");
    }
}

static void add_number(struct command_hook *hook, uint32_t value, uint32_t bits)
{
    add(hook, " %u", (unsigned int)value);
    if ((value >> (bits - 1)) != 0) {
        add(hook, " (signed %d)", (int)value - (1 << bits));
    }
}

/* "00000000: 01 2c     |.,  |", or "Output: 0x2c" of read_byte. Only the LLM knows the order of the bytes and what belongs together. */
void command_after_i2c_read(struct command_hook *hook, const char *output)
{
    const char *s = strchr(output, ':');
    uint32_t data[MAX_DECIMAL];
    size_t n = 0;
    int len;
    unsigned int byte;

    s = s != NULL ? s + 1 : "";
    s += strncmp(s, " 0x", 3) == 0 ? 3 : 0;
    for (; sscanf(s, " %2x%n", &byte, &len) == 1; s += len) {
        if (n == MAX_DECIMAL) {
            return;
        }
        data[n++] = byte;
    }
    if (n == 0) {
        return;
    }
    add(hook, "decimal:");
    if (n == 2) {
        add_number(hook, data[0] << 8 | data[1], 16);
        add(hook, " if the high byte is first,");
        add_number(hook, data[1] << 8 | data[0], 16);
        add(hook, " if the low byte is first");
    }
    else if (n == 1) {
        add_number(hook, data[0], 8);
    }
    else {
        for (size_t i = 0; i < n; i++) {
            add(hook, " %u", (unsigned int)data[i]);
        }
    }
}
#endif
