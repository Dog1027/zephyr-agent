/* Line based terminal on the console serial port */
#ifndef CONSOLE_H
#define CONSOLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Waits for one byte */
uint8_t console_getc(void);

/* Reads a line of UTF-8 text with echo and backspace. Returns its length, or -1
 * if it was cancelled with Ctrl-C. With hidden, shows * instead of the text.
 */
int console_read_line(const char *prompt, char *buf, size_t cap, bool hidden);

/* Asks until the answer is y or n. Ctrl-C means no. */
bool console_confirm(const char *question);

#endif
