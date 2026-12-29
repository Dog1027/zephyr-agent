/* Zephyr has such commands as well, but they are made for people: LLMs misread the table of
 * "i2c scan" and take 0 for the name of the bus, and a negative number of bytes crashes them.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/drivers/i2c.h>

#include "board.h"
#include "commands.h"

#ifdef BOARD_I2C

#define MAX_BYTES 32
#define MAX_DECIMAL 8 /* longer data is rarely numbers */

static const struct device *const bus = DEVICE_DT_GET(BOARD_I2C);

/* Hexadecimal, with or without 0x. Prints an error if it is not in the range. */
static bool parse(const struct shell *sh, const char *s, const char *what, uint32_t min, uint32_t max,
    uint32_t *out)
{
    char *end;

    *out = strtoul(s, &end, 16);
    if (*s == '-' || end == s || *end != '\0' || *out < min || *out > max) {
        shell_print(sh, "error: '%s' is not %s: a hexadecimal number from %x to %x", s, what, min, max);
        return false;
    }
    return true;
}

static bool parse_address(const struct shell *sh, const char *s, uint32_t *out)
{
    return parse(sh, s, "a 7-bit device address", 0, 0x7F, out);
}

/* One or two bytes, depending on the number of digits. Returns the length, 0 after an error. */
static size_t parse_register(const struct shell *sh, const char *s, uint8_t *out)
{
    bool prefix = s[0] == '0' && (s[1] == 'x' || s[1] == 'X');
    size_t len = strlen(s) - (prefix ? 2 : 0) > 2 ? 2 : 1;
    uint32_t reg;

    if (!parse(sh, s, "a register", 0, 0xFFFF, &reg)) {
        return 0;
    }
    out[0] = (uint8_t)(len == 2 ? reg >> 8 : reg);
    out[1] = (uint8_t)reg;
    return len;
}

/* Prints the error of a transfer. The bus itself does not work if it is always busy. */
static int failed(const struct shell *sh, int err, uint32_t address)
{
    if (err == -EBUSY || err == -ETIMEDOUT) {
        shell_print(sh, "error: the I2C bus is blocked. SDA or SCL is always low: check the wiring");
    }
    else {
        shell_print(sh, "error: device 0x%02x does not answer", address);
    }
    return -EIO;
}

static int cmd_scan(const struct shell *sh, size_t argc, char **argv)
{
    uint8_t found[0x78], unused;
    size_t n = 0;

    for (uint8_t address = 0x04; address < sizeof(found); address++) {
        struct i2c_msg msg = { .buf = &unused, .len = 0, .flags = I2C_MSG_WRITE | I2C_MSG_STOP };
        int ret = i2c_transfer(bus, &msg, 1, address);

        if (ret == 0) {
            found[n++] = address;
        }
        else if (ret == -EBUSY || ret == -ETIMEDOUT) {
            return failed(sh, ret, address);
        }
    }
    if (n == 0) {
        shell_print(sh, "no device answers");
        return 0;
    }
    shell_fprintf(sh, SHELL_NORMAL, "%u device%s found:", (unsigned int)n, n == 1 ? "" : "s");
    for (size_t i = 0; i < n; i++) {
        shell_fprintf(sh, SHELL_NORMAL, " 0x%02x", found[i]);
    }
    shell_print(sh, "");
    return 0;
}

static void print_number(const struct shell *sh, uint32_t value, uint32_t bits)
{
    shell_fprintf(sh, SHELL_NORMAL, " %u", (unsigned int)value);
    if ((value >> (bits - 1)) != 0) {
        shell_fprintf(sh, SHELL_NORMAL, " (signed %d)", (int)value - (1 << bits));
    }
}

/* LLMs often make mistakes when they convert hexadecimal numbers. Only the LLM knows the order of
 * the bytes and what belongs together.
 */
static void print_decimal(const struct shell *sh, const uint8_t *data, size_t n)
{
    shell_fprintf(sh, SHELL_NORMAL, "decimal:");
    if (n == 2) {
        print_number(sh, (uint32_t)data[0] << 8 | data[1], 16);
        shell_fprintf(sh, SHELL_NORMAL, " if the high byte is first,");
        print_number(sh, (uint32_t)data[1] << 8 | data[0], 16);
        shell_fprintf(sh, SHELL_NORMAL, " if the low byte is first");
    }
    else if (n == 1) {
        print_number(sh, data[0], 8);
    }
    else {
        for (size_t i = 0; i < n; i++) {
            shell_fprintf(sh, SHELL_NORMAL, " %u", data[i]);
        }
    }
    shell_print(sh, "");
}

/* Sends reg first, unless reg_len is 0. count is NULL for one byte. */
static int read(const struct shell *sh, uint32_t address, const uint8_t *reg, size_t reg_len,
    const char *count)
{
    uint8_t data[MAX_BYTES];
    uint32_t n = 1;
    int ret;

    if (count != NULL && !parse(sh, count, "a number of bytes", 1, MAX_BYTES, &n)) {
        return -EINVAL;
    }
    ret = reg_len > 0 ? i2c_write_read(bus, address, reg, reg_len, data, n)
                      : i2c_read(bus, data, n, address);
    if (ret != 0) {
        return failed(sh, ret, address);
    }
    for (uint32_t i = 0; i < n; i++) {
        shell_fprintf(sh, SHELL_NORMAL, "%s%02x", i > 0 ? " " : "", data[i]);
    }
    shell_print(sh, "");
    if (n <= MAX_DECIMAL) {
        print_decimal(sh, data, n);
    }
    return 0;
}

static int cmd_read(const struct shell *sh, size_t argc, char **argv)
{
    uint32_t address;
    uint8_t reg[2];
    size_t len;

    if (!parse_address(sh, argv[1], &address) || (len = parse_register(sh, argv[2], reg)) == 0) {
        return -EINVAL;
    }
    return read(sh, address, reg, len, argc > 3 ? argv[3] : NULL);
}

static int cmd_direct_read(const struct shell *sh, size_t argc, char **argv)
{
    uint32_t address;

    if (!parse_address(sh, argv[1], &address)) {
        return -EINVAL;
    }
    return read(sh, address, NULL, 0, argc > 2 ? argv[2] : NULL);
}

static int cmd_write(const struct shell *sh, size_t argc, char **argv)
{
    uint8_t data[2 + MAX_BYTES];
    uint32_t address, byte;
    size_t reg_len, len;
    int ret;

    if (!parse_address(sh, argv[1], &address) || (reg_len = parse_register(sh, argv[2], data)) == 0) {
        return -EINVAL;
    }
    len = reg_len;
    for (size_t i = 3; i < argc; i++) {
        if (!parse(sh, argv[i], "one byte", 0, 0xFF, &byte)) {
            return -EINVAL;
        }
        data[len++] = (uint8_t)byte;
    }
    ret = i2c_write(bus, data, len, address);
    if (ret != 0) {
        return failed(sh, ret, address);
    }
    /* With the bytes, so that the LLM sees if it wrote something else than it wanted */
    shell_fprintf(sh, SHELL_NORMAL, "ok: device 0x%02x, register 0x", (unsigned int)address);
    for (size_t i = 0; i < reg_len; i++) {
        shell_fprintf(sh, SHELL_NORMAL, "%02x", data[i]);
    }
    if (len == reg_len) {
        shell_print(sh, ": sent without data");
        return 0;
    }
    shell_fprintf(sh, SHELL_NORMAL, ": wrote %u byte%s:", (unsigned int)(len - reg_len),
        len - reg_len == 1 ? "" : "s");
    for (size_t i = reg_len; i < len; i++) {
        shell_fprintf(sh, SHELL_NORMAL, " %02x", data[i]);
    }
    shell_print(sh, "");
    return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(i2c_commands,
    SHELL_CMD_ARG(scan, NULL, "finds devices", cmd_scan, 1, 0),
    SHELL_CMD_ARG(read, NULL, "reads registers", cmd_read, 3, 1),
    SHELL_CMD_ARG(direct_read, NULL, "reads without a register", cmd_direct_read, 2, 1),
    SHELL_CMD_ARG(write, NULL, "writes registers", cmd_write, 3, MAX_BYTES),
    SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(i2c, &i2c_commands, "I2C", NULL);

#endif
