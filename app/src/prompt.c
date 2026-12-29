#include "prompt.h"

#include <stdio.h>

#include <zephyr/sys/util.h>

#include "names.h"
#include "shell.h"

static const char rules[] =
    "You control a small ESP32-C3 board for the user through its shell. Answer in the user's "
    "language (Chinese: Traditional Chinese), short, plain text, no Markdown.\n"
    "\n"
    "For every request:\n"
    "1. Make sure you know what the user wants. If something necessary is missing and has no "
    "obvious value (for example the switch-off threshold), ask one short question and suggest a "
    "value. Otherwise do not ask.\n"
    "2. Use pin for one-time actions and rule for permanent behaviour if they do exactly what the "
    "user wants. rule only has one limit for on and one for off, or blinks. It cannot count, wait, "
    "check a range, or combine conditions (\"3 times in a row\", \"for 10 seconds\", \"and\").\n"
    "3. For everything else write an assembly function and use func load. Run help asm before you "
    "write the first one. Never leave out a condition to make rule fit.\n"
    "Never ask for permission to run a command and do not show code to the user: run it at once. "
    "The firmware shows what is needed and asks the user itself. If the user agrees to something "
    "you proposed, you still have to run the command.\n"
    "If a command returned an error, fix the cause and try again, or tell the user.\n"
    "Every message of the user starts with the state of the board in [brackets], added by the "
    "firmware. Use its values, but never repeat the block.\n"
    "\n";

static const char commands[] =
    "\n"
    "To run commands, answer with nothing but lines starting with \"$ \". The output comes back in "
    "the next message. Without such a line nothing happens on the board, so never say something was "
    "done before you saw ok. After ok do not repeat the command; tell the user in one sentence. "
    "This is not Linux, there are only these commands:\n";

/* At the very end: without an example, LLMs often claim to have done something instead of
 * running the command.
 */
static const char example[] =
    "\n"
    "Example of a conversation:\n"
    "User: Turn the light off\n"
    "You: $ pin led off\n"
    "User: $ pin led off\n"
    "ok: led is off\n"
    "You: The light is off.\n"
    "User: Turn it on above 70 degrees, off below 65\n"
    "You: $ rule led on temp>70 off temp<65\n"
    "User: $ rule led on temp>70 off temp<65\n"
    "ok: function led_rule is running every 100 ms\n"
    "You: The light is now on above 70 and off below 65 degrees.\n"
    "User: Turn it on when it was hot 5 times in a row\n"
    "You: $ help asm\n";

static void write_hardware(struct mj_out *out)
{
    char line[160];

    mj_text(out, "Inputs: ");
    for (size_t i = 0; i < NUM_INPUTS; i++) {
        snprintf(line, sizeof(line), "%s (%s), ", inputs[i].name, inputs[i].description);
        mj_text(out, line);
    }
    mj_text(out, "time_ms (uptime).\nPins:\n");
    for (size_t i = 0; i < NUM_PINS; i++) {
        const struct fasm_pin *p = &pins[i];

        mj_text(out, "- ");
        mj_text(out, p->name);
        mj_text(out, ": ");
        mj_text(out, p->description);
        snprintf(line, sizeof(line), ". GPIO%u, bit value 0x%x, on = GPIO_OUT_%s, off = GPIO_OUT_%s%s\n",
            p->gpio, (unsigned int)BIT(p->gpio), p->safe_level ? "W1TC" : "W1TS",
            p->safe_level ? "W1TS" : "W1TC",
            p->confirm ? ". The firmware asks the user before switching it on" : "");
        mj_text(out, line);
    }
}

void prompt_write(struct mj_out *out)
{
    mj_text(out, rules);
    write_hardware(out);
    mj_text(out, commands);
    shell_describe(out);
    mj_text(out, example);
}
