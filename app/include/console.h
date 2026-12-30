/* Line based terminal on the console serial port */
#ifndef CONSOLE_H
#define CONSOLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CONSOLE_CTRL_C 0x03

/* Waits for one byte */
uint8_t console_getc(void);

/* Returns true if Ctrl-C was pressed. Other input is kept for console_getc(),
 * which must not run at the same time.
 */
bool console_cancelled(void);

/* Called again and again while console_read_line() waits for the user */
void console_on_idle(void (*handler)(void));

/* Reads a line of UTF-8 text with echo and backspace. Returns its length, or -1
 * if it was cancelled with Ctrl-C. With hidden, shows * instead of the text.
 */
int console_read_line(const char *prompt, char *buf, size_t cap, bool hidden);

/* Asks until the answer is y or n. Ctrl-C means no. */
bool console_confirm(const char *question);

/* While commands run at boot, nobody is there: every question is answered with yes */
void console_set_unattended(bool on);
bool console_is_unattended(void);

#endif
