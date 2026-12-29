#include "tools.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "board.h"
#include "console.h"
#include "isa.h"
#include "names.h"
#include "runtime.h"

#define MAX_SOURCE 4096

#define TOOL(_name, _description, _properties, _required)                                         \
    "{\"name\":\"" _name "\",\"description\":\"" _description                             \
    "\",\"parameters\":{\"type\":\"object\",\"properties\":{" _properties                 \
    "},\"required\":[" _required "]}}"
#define PROP(_name, _type, _description)                                                          \
    "\"" _name "\":{\"type\":\"" _type "\",\"description\":\"" _description "\"}"

/* clang-format off */
const char tools_json[] = "["
    TOOL("get_status", "Read all inputs, the state of all pins and the loaded functions.", "", "")
    ","
    TOOL("set_pin", "Switch an output pin on or off once, right now.",
        PROP("pin", "string", "Pin name, e.g. led") ","
        PROP("on", "boolean", "true = on, false = off"),
        "\"pin\",\"on\"")
    ","
    TOOL("add_rule",
        "Start a permanent rule that controls a pin. Same name replaces the old rule.",
        "\"type\":{\"type\":\"string\",\"enum\":[\"above\",\"below\",\"blink\"],\"description\":"
            "\"above: pin on when input > on_value, off when input < off_value. "
            "below: pin on when input < on_value, off when input > off_value. "
            "blink: toggle every period_ms\"},"
        PROP("name", "string", "Short name: letters, digits, underscore") ","
        PROP("pin", "string", "Pin name") ","
        PROP("input", "string", "Input name, for above and below") ","
        PROP("on_value", "integer", "Threshold to switch on, for above and below") ","
        PROP("off_value", "integer", "Threshold to switch off. above: lower than on_value. "
            "below: higher than on_value") ","
        PROP("period_ms", "integer", "Multiple of 10. Default 100, for blink 500"),
        "\"type\",\"name\",\"pin\"")
    ","
    TOOL("load_function",
        "Last resort, only if set_pin and add_rule cannot do it: load your own assembly function. "
        "The user is asked for permission.",
        PROP("source", "string", "Assembly source") ","
        PROP("description", "string",
            "For the user, in the user's language: what it reads, which pin it controls and when"),
        "\"source\",\"description\"")
    ","
    TOOL("remove_function", "Stop and remove a rule or function.",
        PROP("name", "string", "Name"), "\"name\"")
"]";
/* clang-format on */

static struct fasm as;
static char source[MAX_SOURCE];

struct text {
    char *s;
    size_t cap;
    size_t len;
    enum tools_status status;
};

__attribute__((format(printf, 2, 3))) static void append(struct text *t, const char *fmt, ...)
{
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = vsnprintf(t->s + t->len, t->cap - t->len, fmt, ap);
    va_end(ap);
    t->len = MIN(t->len + (size_t)MAX(n, 0), t->cap - 1);
}

static bool pin_is_on(const struct fasm_pin *pin)
{
    bool high = (board_gpio_read() & BIT(pin->gpio)) != 0;

    return high != (pin->safe_level != 0);
}

/* By name, "GPIO8" or "8" */
static const struct fasm_pin *find_pin(struct mj v)
{
    char name[MAX_PIN_NAME + 1];
    char number[8];

    if (mj_string(v, name, sizeof(name)) < 0) {
        int32_t n;

        if (!mj_int(v, &n)) {
            return NULL;
        }
        snprintf(name, sizeof(name), "%d", (int)n);
    }
    for (size_t i = 0; i < ARRAY_SIZE(pins); i++) {
        snprintf(number, sizeof(number), "GPIO%u", pins[i].gpio);
        if (strcasecmp(name, pins[i].name) == 0 || strcasecmp(name, number) == 0
            || strcmp(name, number + 4) == 0) {
            return &pins[i];
        }
    }
    return NULL;
}

/* An "input" is a read-only ctx field */
static bool is_input(const struct fasm_field *f)
{
    return f->perm == FASM_R;
}

static void unknown_pin(struct text *out)
{
    append(out, "error: unknown pin. Available:");
    for (size_t i = 0; i < ARRAY_SIZE(pins); i++) {
        append(out, " %s", pins[i].name);
    }
}

void tools_describe_hardware(struct mj_out *out)
{
    char line[160];

    mj_text(out, "Inputs: temp (chip temperature, degrees Celsius), time_ms (uptime).\nPins:\n");
    for (size_t i = 0; i < ARRAY_SIZE(pins); i++) {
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

void tools_status(char *buf, size_t cap)
{
    struct text out = { .s = buf, .cap = cap };
    struct runtime_info info;
    int32_t temp = 0;
    size_t functions = 0;

    if (board_read_temp(&temp) == 0) {
        append(&out, "temp: %d C\n", (int)temp);
    }
    append(&out, "uptime: %u s\n", (unsigned int)(k_uptime_get() / 1000));
    for (size_t i = 0; i < ARRAY_SIZE(pins); i++) {
        append(&out, "pin %s (GPIO%u): %s\n", pins[i].name, pins[i].gpio,
            pin_is_on(&pins[i]) ? "on" : "off");
    }
    for (size_t i = 0; i < RUNTIME_MAX_FUNCS; i++) {
        if (!runtime_get(i, &info)) {
            continue;
        }
        functions++;
        append(&out, "function %s: %s, every %u ms, %u runs, %u failures", info.name,
            info.disabled ? "disabled after failures" : "running", (unsigned int)info.period_ms,
            (unsigned int)info.runs, (unsigned int)info.fails);
        if (info.last_fail != 0) {
            append(&out, ", last failure code %d", (int)info.last_fail);
        }
        append(&out, "\n");
    }
    if (functions == 0) {
        append(&out, "no functions loaded\n");
    }
}

static bool pins_need_confirmation(uint32_t mask)
{
    for (size_t i = 0; i < ARRAY_SIZE(pins); i++) {
        if ((mask & BIT(pins[i].gpio)) != 0 && pins[i].confirm) {
            return true;
        }
    }
    return false;
}

static void set_pin(struct mj args, struct text *out)
{
    const struct fasm_pin *pin = find_pin(mj_get(args, "pin"));
    char owner[FASM_MAX_NAME + 1];
    bool on;

    if (pin == NULL) {
        unknown_pin(out);
        return;
    }
    if (!mj_bool(mj_get(args, "on"), &on)) {
        append(out, "error: 'on' must be true or false");
        return;
    }
    if (on && pin->confirm) {
        printk("即將開啟 %s（GPIO%u）。", pin->name, pin->gpio);
        if (!console_confirm("要繼續嗎？")) {
            append(out, "The user refused.");
            out->status = TOOLS_REFUSED;
            return;
        }
    }
    if (!runtime_set_pin(pin->gpio, on != (pin->safe_level != 0), owner)) {
        append(out, "error: the pin is used by function %s. Remove it first if the user wants that.",
            owner);
        return;
    }
    append(out, "ok: %s is %s", pin->name, on ? "on" : "off");
    out->status = TOOLS_DONE;
}

/* "error: line 5 "li a7, 3": ". LLMs are bad at counting lines, so quote it. */
static void append_error_line(struct text *out, unsigned int line)
{
    const char *s = source;
    int len;

    if (line == 0) {
        append(out, "error: ");
        return;
    }
    for (unsigned int i = 1; i < line; i++) {
        const char *next = strchr(s, '\n');

        if (next == NULL) {
            break;
        }
        s = next + 1;
    }
    s += strspn(s, " \t");
    len = (int)strcspn(s, "\r\n");
    append(out, "error: line %u \"%.*s\": ", line, MIN(len, 80), s);
}

static void describe_error(enum runtime_err err, struct text *out)
{
    if (err == RUNTIME_E_ASM) {
        append_error_line(out, as.err_line);
        append(out, "%s: %s", fasm_err_name(as.err), as.err_msg);
    }
    else if (err == RUNTIME_E_FULL) {
        append(out, "error: all %d places are used, remove a function first", RUNTIME_MAX_FUNCS);
    }
    else {
        append(out, "error: not found");
    }
}

/* source holds the program. description is NULL for templates; if it is empty, the user sees the
 * program instead. Returns true if it runs now. */
static bool load(const char *description, struct text *out)
{
    enum runtime_err err = runtime_check(source, strlen(source), &as);

    if (err != RUNTIME_OK) {
        describe_error(err, out);
        return false;
    }

    /* The facts come from the program itself, not from the LLM */
    if (description != NULL || pins_need_confirmation(as.gpio_used)) {
        printk("\n--- 函式 %s，每 %u ms 執行一次 ---\n", as.name, (unsigned int)as.period_ms);
        printk("控制腳位：");
        for (size_t i = 0; i < ARRAY_SIZE(pins); i++) {
            if ((as.gpio_used & BIT(pins[i].gpio)) != 0) {
                printk("%s（GPIO%u） ", pins[i].name, pins[i].gpio);
            }
        }
        printk("%s\n", as.gpio_used == 0 ? "無" : "");
        if (description != NULL && description[0] == '\0') {
            printk("%s\n", source);
        }
        else if (description != NULL) {
            printk("說明：%s\n", description);
        }
        if (!console_confirm("要載入嗎？")) {
            append(out, "The user refused.");
            out->status = TOOLS_REFUSED;
            return false;
        }
    }

    err = runtime_load(source, strlen(source), &as);
    if (err != RUNTIME_OK) {
        describe_error(err, out);
        return false;
    }
    append(out, "ok: function %s is running every %u ms", as.name, (unsigned int)as.period_ms);
    out->status = TOOLS_DONE;
    return true;
}

static void load_function(struct mj args, struct text *out)
{
    static char description[512];

    if (mj_string(mj_get(args, "source"), source, sizeof(source)) <= 0) {
        append(out, "error: source is missing or longer than %d bytes", MAX_SOURCE - 1);
        return;
    }
    if (mj_string(mj_get(args, "description"), description, sizeof(description)) <= 0) {
        append(out, "error: description is missing or too long");
        return;
    }
    load(description, out);
}

enum tools_status tools_load_program(const char *program, size_t len, char *result, size_t cap)
{
    struct text out = { .s = result, .cap = cap };

    result[0] = '\0';
    if (len >= sizeof(source)) {
        append(&out, "error: source is longer than %d bytes", MAX_SOURCE - 1);
        return out.status;
    }
    memcpy(source, program, len);
    source[len] = '\0';
    load("", &out);
    return out.status;
}

/* --- Templates --- */

static void add_rule(struct mj args, struct text *out)
{
    const struct fasm_pin *pin = find_pin(mj_get(args, "pin"));
    char type[8], name[FASM_MAX_NAME + 1], input[16];
    struct isa_rule rule = { .name = name, .input = input };
    int32_t on_value, off_value, period;
    bool known_input = false;

    if (mj_string(mj_get(args, "type"), type, sizeof(type)) < 0
        || (strcmp(type, "above") != 0 && strcmp(type, "below") != 0
            && strcmp(type, "blink") != 0)) {
        append(out, "error: type must be above, below or blink");
        return;
    }
    if (mj_string(mj_get(args, "name"), name, sizeof(name)) <= 0
        || strspn(name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")
            != strlen(name)) {
        append(out, "error: name must be 1-%d letters, digits or underscores", FASM_MAX_NAME);
        return;
    }
    if (pin == NULL) {
        unknown_pin(out);
        return;
    }
    rule.on_reg = pin->safe_level ? "GPIO_OUT_W1TC" : "GPIO_OUT_W1TS";
    rule.off_reg = pin->safe_level ? "GPIO_OUT_W1TS" : "GPIO_OUT_W1TC";
    rule.mask = BIT(pin->gpio);

    if (strcmp(type, "blink") == 0) {
        if (!mj_int(mj_get(args, "period_ms"), &period)) {
            period = 500;
        }
        rule.period_ms = period;
        isa_write_blink(source, sizeof(source), &rule);
        if (load(NULL, out)) {
            append(out, ": %s toggles", pin->name);
        }
        return;
    }

    if (mj_string(mj_get(args, "input"), input, sizeof(input)) > 0) {
        for (size_t i = 0; i < names_env.num_fields; i++) {
            known_input |= is_input(&names_env.fields[i])
                && strcmp(names_env.fields[i].name, input) == 0;
        }
    }
    if (!known_input) {
        append(out, "error: unknown input. Available:");
        for (size_t i = 0; i < names_env.num_fields; i++) {
            if (is_input(&names_env.fields[i])) {
                append(out, " %s", names_env.fields[i].name);
            }
        }
        return;
    }
    if (!mj_int(mj_get(args, "on_value"), &on_value)
        || !mj_int(mj_get(args, "off_value"), &off_value)) {
        append(out, "error: on_value and off_value must be integers");
        return;
    }
    rule.above = strcmp(type, "above") == 0;
    if (rule.above ? off_value > on_value : off_value < on_value) {
        append(out, "error: off_value must be %s than on_value", rule.above ? "lower" : "higher");
        return;
    }
    if (!mj_int(mj_get(args, "period_ms"), &period)) {
        period = 100;
    }

    rule.period_ms = period;
    rule.on_value = on_value;
    rule.off_value = off_value;
    isa_write_threshold(source, sizeof(source), &rule);
    /* What the rule really does, in case the LLM tells the user something else */
    if (load(NULL, out)) {
        append(out, ": %s on when %s %c %d, off when %s %c %d", pin->name, input,
            rule.above ? '>' : '<', (int)on_value, input, rule.above ? '<' : '>', (int)off_value);
    }
}

static void remove_function(struct mj args, struct text *out)
{
    char name[FASM_MAX_NAME + 1];

    if (mj_string(mj_get(args, "name"), name, sizeof(name)) < 0
        || runtime_remove(name) != RUNTIME_OK) {
        append(out, "error: no function with this name");
        return;
    }
    append(out, "ok: %s removed, its pins are off", name);
    out->status = TOOLS_DONE;
}

enum tools_status tools_call(const char *name, struct mj args, char *result, size_t cap)
{
    struct text out = { .s = result, .cap = cap };

    result[0] = '\0';
    if (strcmp(name, "get_status") == 0) {
        tools_status(result, cap);
    }
    else if (strcmp(name, "set_pin") == 0) {
        set_pin(args, &out);
    }
    else if (strcmp(name, "add_rule") == 0) {
        add_rule(args, &out);
    }
    else if (strcmp(name, "load_function") == 0) {
        load_function(args, &out);
    }
    else if (strcmp(name, "remove_function") == 0) {
        remove_function(args, &out);
    }
    else {
        append(&out, "error: unknown tool");
    }
    return out.status;
}
