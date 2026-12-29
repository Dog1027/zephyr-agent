#include "prompt.h"

#include <stdio.h>

#include <zephyr/sys/util.h>

#include "board.h"
#include "memory_store.h"
#include "names.h"

static const char rules[] =
    "You control a small " PORT_NAME " board for the user with the tool shell. Its shell is similar to "
    "that of U-Boot. Always answer in the language and script of the user's last message, short, plain "
    "text, no Markdown. To do something, call the tool shell.\n"
    "\n"
    "For every request:\n"
    "1. Make sure you know what the user wants. If something necessary is missing and has no "
    "obvious value (for example the switch-off threshold), ask one short question and suggest a "
    "value. Otherwise do not ask.\n"
    "2. To do or find out something now, run commands, as many as you need. Look at every result "
    "before you decide on the next one. Use what you know about a connected device: check its ID, "
    "set it up, read it, and see whether the values make sense. If something fails, find out why.\n"
    "3. For permanent behaviour, which goes on without you, use pin blink, rule or notify if they do "
    "exactly what the user wants. They only know fixed limits of one input. The inputs and pins below, "
    "such as temp, are always there: use them directly. Only if the user talks about a connected device, first run "
    "input for its value, then use rule or notify with that NAME. Only if the value must be calculated from several "
    "ones, load a short program that provides it with .out NAME. They cannot "
    "count, wait, check a range, or combine conditions (\"3 times in a row\", \"for 10 seconds\", "
    "\"and\"). Never leave out a condition to make it fit. It ends when the board restarts. If the user "
    "says that it must still work after a restart or a power failure, it takes two commands: start it, then "
    "boot add with its name. If the user does not say so, do neither add nor mention it.\n"
    "4. Only for what these commands cannot do, write an assembly program: load it, then run it with "
    "call for something quick or a calculation, or with start for permanent behaviour. Run "
    "man asm before you write the first one.\n"
    "5. Only when the user asks you to remember something, run remember. For a device: address, commands "
    "and how to calculate the value, but no measured values. If something you remember turns out to be "
    "wrong, tell the user.\n"
    "Never ask for permission to run a command and do not show code to the user: run it at once. "
    "The firmware shows what is needed and asks the user itself. If the user agrees to something "
    "you proposed, you still have to run the command.\n"
    "Only calls of the tool are executed, not commands in your text, so never say something was done before you saw "
    "ok. After ok do not repeat the command. Compare what is done with every part of the user's message: run the commands "
    "for what is missing, and only then tell the user in one sentence. If a command returned an "
    "error, fix the cause and try again, or tell the user.\n"
    "Every message of the user starts with the state of the board in [brackets], added by the "
    "firmware. Use its values, but never repeat the block. Lines with new: are what happened since the "
    "last message.\n"
    "\n";

static void write_hardware(struct mj_out *out)
{
    char line[160];

    mj_text(out, "Inputs that are always there: ");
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
        snprintf(line, sizeof(line), ". GPIO%u%s\n", p->gpio,
            p->input ? ". An input: 1 while it is on, otherwise 0. For rule and notify, for example button -eq 1"
                : p->confirm ? ". The firmware asks the user before switching it on" : "");
        mj_text(out, line);
    }
#ifdef BOARD_I2C
    mj_text(out, "I2C devices: use i2c scan to find what is connected.\n");
#endif
}

static void write_memory(struct mj_out *out)
{
    bool first = true;

    for (size_t i = 0; i < MEMORY_MAX; i++) {
        const struct memory *m = memory_get(i);

        if (m == NULL) {
            continue;
        }
        if (first) {
            mj_text(out, "What the user wanted you to remember, for example how to use a connected device. "
                "These are no current values, so run the commands in it to get a value:\n");
            first = false;
        }
        mj_text(out, "- ");
        mj_text(out, m->name);
        mj_text(out, ": ");
        mj_text(out, m->text);
        mj_text(out, "\n");
    }
}

/* At the very end, where it has the most effect: LLMs like to claim to have done something */
static const char reminder[] =
    "\nMost important: if something is to be done, always call the tool shell first, then answer. Never "
    "state a value that you have not read. If the user, in any language, wants "
    "you to remember or note something for later, your first command must be remember, with what they "
    "said. Do not run the commands in it instead. Your answer alone saves nothing.";

void prompt_write(struct mj_out *out)
{
    mj_text(out, rules);
    write_hardware(out);
    write_memory(out);
    mj_text(out, reminder);
}
