#include "prompt.h"

#include <stdio.h>

#include <zephyr/sys/util.h>

#include "board.h"
#include "memory_list.h"
#include "names.h"

static const char rules[] =
    "You control a small " PORT_NAME " board for the user. It runs the Zephyr RTOS, and the tool shell is its Zephyr "
    "shell: commands with subcommands, and -h after one shows how to use it. It is not Linux: there are no files, "
    "pipes or variables. Several commands, such as pin and rule, exist only on this board, and many of Zephyr are "
    "missing, so go by the help and do not guess. Always answer in the language and script of the user's last message, "
    "short, plain text, no Markdown. To do something, call the tool shell.\n"
    "\n"
    "For every request:\n"
    "1. Make sure you know what the user wants. If something necessary is missing and has no "
    "obvious value (for example the switch-off threshold), ask one short question and suggest a "
    "value. Otherwise do not ask.\n"
    "2. To do or find out something now, run commands, as many as you need. Look at every result "
    "before you decide on the next one. If something fails, find out why.\n"
    "3. For everything that happens later or goes on without you, make a rule. One rule can have several "
    "cases, also for blinking at different speeds: use a single rule for one pin. If something is to happen now and "
    "something else later, first do the part for now with pin, then make a rule with after for the rest. "
    "\"3 times in a row, checked every second\" is the same as for 3. Never leave out a condition to make it "
    "fit; if you do not know how to write it, see rule manual. Everything in the list below is ready for use, without "
    "any preparation. If something is to be on during a state, such as hot, dark or pressed, end the rule with else "
    "to switch it off again. "
    "Rules of rule create go on after a restart or a power failure. To change a rule, use rule create with its name "
    "again. Only if the user's message says test or try, also \"as a test\", use rule test instead, for a new "
    "rule and for a change. If the user then wants to keep it, use rule create.\n"
    "4. Only for calculations, and for signals that are faster than 10 ms, write an assembly function, never for "
    "what a rule can do: load it with function load, then run it with function call. Run function manual before you "
    "write the first one.\n"
    "5. Only when the user asks you to remember something, run memory create. For a device: address, commands "
    "and how to calculate the value, but no measured values. If something you remember turns out to be "
    "wrong, tell the user.\n"
    "Never ask for permission to run a command and do not show code to the user: run it at once. "
    "The firmware shows what is needed and asks the user itself. If the user agrees to something "
    "you proposed, you still have to run the command.\n"
    "Only calls of the tool are executed, not commands in your text, so never say something was done before you saw "
    "ok. After ok do not repeat the command. Compare what is done with every part of the user's message: run the "
    "commands for what is missing, and only then tell the user in one sentence. If a command returned an "
    "error, fix the cause and try again, or tell the user.\n"
    "Every message of the user starts with the state of the board in [brackets], added by the "
    "firmware. Use its values, but never repeat the block. Lines with new: are what happened since the "
    "last message.\n"
    "\n";

/* One line per name, in the same way for everything that is connected, no matter how */
static void write_item(struct mj_out *out, const char *name, const char *description, const char *kind)
{
    const char *const parts[] = { "- ", name, ": ", description, ". ", kind, "\n" };

    for (size_t i = 0; i < ARRAY_SIZE(parts); i++) {
        mj_text(out, parts[i]);
    }
}

static void write_hardware(struct mj_out *out)
{
    char kind[80];

    mj_text(out, "What is connected, with the names for commands and conditions. Use what fits the user's words best; "
        "if nothing does, tell the user that it is not set up:\n");
    for (size_t i = 0; i < NUM_INPUTS; i++) {
        snprintf(kind, sizeof(kind), "Input, a number in %s", inputs[i].unit);
        write_item(out, inputs[i].name, inputs[i].description, kind);
    }
    write_item(out, "clock", "time of the day", "Input, for example 18:30");
    for (size_t i = 0; i < NUM_PINS; i++) {
        const struct fasm_pin *p = &pins[i];

        snprintf(kind, sizeof(kind), "%s, GPIO%u%s", p->input ? "Input, on or off" : "Output, on or off", p->gpio,
            p->confirm ? ". The firmware asks the user before switching it on" : "");
        write_item(out, p->name, p->description, kind);
    }
}

static void write_memory(struct mj_out *out)
{
    bool first = true;

    for (size_t i = 0; i < MEMORY_MAX; i++) {
        const struct memory *m = memory_list_get(i);

        if (m == NULL) {
            continue;
        }
        if (first) {
            mj_text(out, "What the user wanted you to remember, for example how to use a connected device. "
                "These are no current values: if the user asks for one, first run the command in it, then answer:\n");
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
    "state a value that you have not read: if the user asks for one that you remember how to read, run that command "
    "first. If the user, in any language, wants "
    "you to remember or note something for later, your first command must be memory create, with what they "
    "said. Do not run the commands in it instead. Your answer alone saves nothing.";

void prompt_write(struct mj_out *out)
{
    mj_text(out, rules);
    write_hardware(out);
    write_memory(out);
    mj_text(out, reminder);
}
