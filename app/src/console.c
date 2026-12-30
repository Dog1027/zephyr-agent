#include "console.h"

#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>

#include "events.h"

static const struct device *const uart = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));

/* Typed while console_cancelled() was looking for Ctrl-C */
static struct {
    uint8_t data[128];
    size_t head;
    size_t count;
} pending;

static void keep(uint8_t c)
{
    if (pending.count < sizeof(pending.data)) {
        pending.data[(pending.head + pending.count++) % sizeof(pending.data)] = c;
    }
}

bool console_cancelled(void)
{
    unsigned char c;

    while (uart_poll_in(uart, &c) == 0) {
        if (c == CONSOLE_CTRL_C) {
            pending.count = 0;
            return true;
        }
        keep(c);
    }
    return false;
}

static bool has_input(void)
{
    unsigned char c;

    if (pending.count == 0 && uart_poll_in(uart, &c) == 0) {
        keep(c);
    }
    return pending.count > 0;
}

/* Polling is enough: the hardware buffers input and makes the sender wait when
 * its buffer is full (USB), so nothing is lost between two polls.
 */
uint8_t console_getc(void)
{
    unsigned char c;

    if (pending.count > 0) {
        c = pending.data[pending.head];
        pending.head = (pending.head + 1) % sizeof(pending.data);
        pending.count--;
        return c;
    }
    while (uart_poll_in(uart, &c) != 0) {
        k_msleep(2);
    }
    return c;
}

/* Terminal columns of a character, given its first byte: CJK characters and
 * emoji have 3 or 4 bytes and are two columns wide.
 */
static int columns(uint8_t first)
{
    return first >= 0xE0 ? 2 : 1;
}

static void skip_escape_sequence(void)
{
    uint8_t c = console_getc();

    if (c == '[' || c == 'O') {
        do {
            c = console_getc();
        } while (c < 0x40 || c > 0x7E);
    }
}

/* Events are shown above the line that is being typed */
static void show_events(const char *prompt, const char *buf, size_t n)
{
    printk(n > 0 ? "\n" : "\r");
    events_print();
    printk("%s%.*s", prompt, (int)n, buf);
}

static void (*idle)(void);

void console_on_idle(void (*handler)(void))
{
    idle = handler;
}

static int read_line(const char *prompt, char *buf, size_t cap, bool hidden, bool events)
{
    static bool last_was_cr;
    size_t n = 0;

    printk("%s", prompt);
    while (true) {
        uint8_t c;
        bool skip_lf;

        while (events && !has_input()) {
            if (events_pending()) {
                show_events(prompt, buf, n);
            }
            if (idle != NULL) {
                idle();
            }
            k_msleep(2);
        }
        c = console_getc();
        skip_lf = last_was_cr && c == '\n';
        last_was_cr = c == '\r';
        if (skip_lf) {
            continue;
        }

        if (c == '\r' || c == '\n') {
            buf[n] = '\0';
            printk("\n");
            return (int)n;
        }
        if (c == CONSOLE_CTRL_C) {
            buf[0] = '\0';
            printk("^C\n");
            return -1;
        }
        if (c == 0x1B) {
            skip_escape_sequence();
        }
        else if (c == 0x7F || c == '\b') {
            int width;

            if (n == 0) {
                continue;
            }
            do {
                n--;
            } while (n > 0 && ((uint8_t)buf[n] & 0xC0) == 0x80);
            width = hidden ? 1 : columns((uint8_t)buf[n]);
            while (width-- > 0) {
                printk("\b \b");
            }
        }
        else if (c >= 0x20 && n + 1 < cap) {
            buf[n++] = (char)c;
            if (!hidden) {
                printk("%c", c);
            }
            else if ((c & 0xC0) != 0x80) {
                printk("*");
            }
        }
    }
}

int console_read_line(const char *prompt, char *buf, size_t cap, bool hidden)
{
    return read_line(prompt, buf, cap, hidden, !hidden);
}

static bool unattended;

void console_set_unattended(bool on)
{
    unattended = on;
}

bool console_is_unattended(void)
{
    return unattended;
}

bool console_confirm(const char *question)
{
    char answer[8];

    if (unattended) {
        return true;
    }

    while (true) {
        printk("%s", question);
        if (read_line(" (y/n) ", answer, sizeof(answer), false, false) < 0) {
            return false;
        }
        if (strcmp(answer, "y") == 0 || strcmp(answer, "Y") == 0) {
            return true;
        }
        if (strcmp(answer, "n") == 0 || strcmp(answer, "N") == 0) {
            return false;
        }
    }
}
