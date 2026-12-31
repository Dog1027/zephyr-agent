/* What all parts share. Without Zephyr, because the host tests use it as well. */
#ifndef BASE_H
#define BASE_H

#include <stdbool.h>
#include <stdint.h>

/* Of rules and functions, without the 0 at the end */
#define APP_MAX_NAME 31
/* Numbers that a function gets */
#define APP_MAX_ARGS 7

/* For texts that only make sense with rules or functions, or without. The host tests have both. In llm/, the marks
 * {rules:A|B} and {functions:A|B} do the same.
 */
#if defined(CONFIG_APP_RULES) || !defined(__ZEPHYR__)
#define APP_HAS_RULES 1
#define RULES_TEXT(text) text
#define RULES_NONE_TEXT(text) ""
#else
#define APP_HAS_RULES 0
#define RULES_TEXT(text) ""
#define RULES_NONE_TEXT(text) text
#endif
#if defined(CONFIG_APP_ASSEMBLY) || !defined(__ZEPHYR__)
#define FUNCTIONS_TEXT(text) text
#define FUNCTIONS_NONE_TEXT(text) ""
#else
#define FUNCTIONS_TEXT(text) ""
#define FUNCTIONS_NONE_TEXT(text) text
#endif

struct pin {
    const char *name;
    const char *description;
    uint8_t gpio;
    bool input; /* cannot be switched */
};

#endif
