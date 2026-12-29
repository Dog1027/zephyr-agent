# ESP32 LLM hardware agent

[繁體中文](README.zh-TW.md)

Tell a microcontroller what you want in plain language, over its serial port. The board asks an LLM over
Wi-Fi, and the LLM works through a small shell **on the board**: it switches pins, talks to I2C devices
and sets up rules. If no command can do the job, it writes an assembly function, which the board itself
checks, assembles and runs from RAM. No reflashing, no external compiler, no software on the PC except a
serial terminal and an LLM server.

```
> turn on the LED when it gets above 65 degrees, off below 60
  $ rule led on temp -gt 65 off temp -lt 60
  ok: function led_rule is running every 100 ms: led on when temp > 65, off when temp < 60
  Not saved. If the user asked for it to survive a restart, now call save led_rule yourself
Done. The LED switches on above 65 °C and off below 60 °C.
```

Runs on Zephyr RTOS. The LLM is told to answer in the language of the user. Tested boards:

| `chip` | Zephyr board | LED | I2C SDA, SCL | Not usable |
| --- | --- | --- | --- | --- |
| `esp32c6` (default) | `xiao_esp32c6/esp32c6/hpcore` | GPIO15 | GPIO22, GPIO23 | GPIO12–13, 24–30 |
| `esp32c3` | `esp32c3_devkitc/esp32c3`, also for modules with an LED on GPIO8 | GPIO8 | GPIO1, GPIO3 | GPIO12–19 |

## Quick start

You need one of these boards and an OpenAI-compatible LLM server **with tool calls** that accepts
connections from the local network.

1. Open the project in its dev container.
2. Check the port and flash settings in `justfile`, then build, flash and open the chat: `just run`, or
   `just chip=esp32c3 run` for the other board. Each board gets its own firmware, built from the same code.
3. In the chat:

```
/wifi MyNetwork
/server http://192.168.1.10:52625/v1
/models
/model qwen3.5-dflash2:9b
```

These settings are kept in flash. **The Wi-Fi password is stored as plain text.**

| Input | Effect |
| --- | --- |
| `/wifi`, `/server`, `/models`, `/model` | Set up the connection |
| `/status` | Connection, temperature, pins, functions |
| `/clear` | Clear the conversation |
| `/debug on`, `raw`, `off` | Show what is sent to and received from the LLM |
| `! COMMAND` | Run any command below except `load` yourself, also without a connection |
| Ctrl-C | Cancel a request |
| anything else | Goes to the LLM |

## How it works

```
Serial terminal
   │ USB: chat text only
Board: chat, shell, whitelist, assembler, function loop
   │ Wi-Fi: HTTP
LLM server (OpenAI-compatible)
```

1. The LLM is told to ask if something necessary is missing, such as a switch-off threshold, and otherwise to
   start at once. Small models often choose a value themselves instead.
2. For things to do now, it runs commands, looks at each result and decides on the next one.
3. For permanent behaviour, it uses `pin blink`, `input`, `rule` or `notify`. These go on without the LLM.
4. Only if that is not enough, it writes assembly and runs `load`.

The LLM is trusted to mean well, but not to make no mistakes. All checks and questions to the user are in
the firmware and do not depend on the LLM. Commands that only appear in the text of an answer are never
run, and the firmware points out if an answer changed nothing on the board.

## Commands

The LLM has a single tool, `shell`, with a single argument, `command`. Names and syntax follow Unix shells
and U-Boot, because LLMs know them.

| Command | Purpose |
| --- | --- |
| `status` | Inputs, pins and functions |
| `pin PIN on\|off` | Switch a pin once |
| `pin PIN blink MS` | Blink |
| `rule PIN on INPUT -gt N off INPUT -lt N` | Switch a pin at limits, also the other way round |
| `input NAME FUNCTION NUMBER...` | Provide a sensor value as an input for `rule` and `notify` |
| `notify INPUT -gt N` | Tell the user when an input gets above (`-gt`) or below (`-lt`) a limit |
| `i2c scan` | List the connected devices |
| `i2c read ADDR REG [COUNT]` | Read up to 32 bytes; up to 8 are also shown as decimal numbers |
| `i2c write ADDR REG [BYTE...]` | Write, without a count. `REG` can be a 16-bit command such as `2400` |
| `i2c direct_read ADDR [COUNT]` | Read without sending a register first |
| `call NAME NUMBER...` | Call a firmware function once, as programs can |
| `sleep SECONDS` | Wait up to 60 s, for example for a measurement |
| `load <<EOF` … `EOF` | Run an assembly program. **Always asks the user first** |
| `save NAME` | Start a rule or function again after every restart |
| `kill NAME` | Remove a rule or function, also a saved one |
| `remember [NAME TEXT]`, `forget NAME` | Long-term memory; `remember` alone lists it |
| `help`, `man asm` | List of commands, assembly manual |

* All numbers in `i2c` commands are hexadecimal. In `call` and `input`, they are decimal, or hexadecimal with `0x`.
* The whitelist `allowed[]` in `app/src/shell.c` is the one check that all commands share. The help and the
  description for the LLM come from the same table.
* A new `rule` or `blink` for a pin replaces the old one.
* Pins marked `confirm` in the devicetree need a yes from the user each time a command switches them on or
  starts to control them. Switching off needs none.
* While working on one request, the LLM cannot repeat a failed command unchanged, unless the board has changed
  since or the hardware did not answer.

### Sensor values

The chip temperature `temp` is always an input. `input` adds others. The board then reads the value every second:

```
! input humidity i2c_read 0x50 0x20 1
! rule led on humidity -gt 70 off humidity -lt 60
```

`status` shows the value. If the sensor fails 3 times in a row or `read_humidity` is removed, everything that uses
`humidity` waits with its pins off. Values that must be calculated need an [assembly function](docs/assembly.md).

### Notifications

`notify`, `call notify` in assembly, and functions that were stopped after errors report by themselves. The
user sees it at once, or after the current answer of the LLM; the LLM sees it with the next message. Notifications do **not** start the LLM.

### Saved functions

After a restart, only rules and functions that were saved start again. Save them yourself, or tell the LLM to keep
them:

```
! save led_rule
```

Functions written by the LLM, and those that use a `confirm` pin, need a yes to be saved, because nobody is asked
at boot. If a function crashed or hung, or the supply voltage was too low, the board starts none of them the next
time and says so. Up to 8 can be saved.

### Long-term memory

Keeps how to use a device, so that the LLM need not find out again. Enter it yourself or tell the LLM to
remember it; it does not do so unasked.

```
! remember sht31 at 44: i2c write 44 2400, sleep 0.02, i2c direct_read 44 6. temp = -45 + 175 * raw / 65535
```

Up to 8 entries of 200 bytes, stored in flash and part of every request. If it is full, the oldest entry is
forgotten and shown. Entries written by the LLM can be wrong: it really saved something only if you see
`ok: remembered …`.

## Hardware

**Pins** are defined only in the devicetree, in the overlay of the board in `app/boards/`. Add a node, then build
and flash:

```dts
agent-pins {
    compatible = "agent,pins";

    water-pump {                                /* water_pump in the chat */
        gpios = <&gpio0 10 GPIO_ACTIVE_HIGH>;
        description = "Water pump";             /* for the LLM */
        confirm;                                /* ask before switching it on */
    };
};
```

Only outputs are supported. All pins are off at boot. By default, only the LED is available. The pins that cannot
be used are for flash and USB.

**I2C**: 100 kHz, 3.3 V, on the pins in the table above. The bus is chosen in the same file. The internal pull-ups are only enough
for short wires.

## Assembly functions

If the commands are not enough, the LLM writes a function like this one. The board shows it to you and asks
before it runs.

```asm
.func   too_hot                 # LED on while it is above 60 degrees
.period 100                     # ms. Without it, the program runs once
        lw   t0, ctx.temp
        li   t1, 60
        li   a0, led
        slt  a1, t1, t0
        call pin_set
        ret
```

The board only accepts programs that stay within their limits: known names only, no jumps back, at most 128
instructions. It **cannot know whether the logic is right**, so protect dangerous hardware with hardware. Up to
8 functions, rules included, run at the same time. A function that keeps failing is stopped. After a crash or a
hang, the board restarts.

See [Assembly functions](docs/assembly.md) for the format, the checks and how functions run.

## Limits

* **HTTP only**, without encryption or API key: use it only in a network you trust. Others in it could read the
  chat or pretend to be the LLM. For cloud models, run a proxy such as LiteLLM, Caddy or nginx in the local
  network that adds HTTPS and the API key.
* **After a restart, rules and functions are gone unless you saved them.** They go on while the LLM or Wi-Fi is
  down.
* I2C is tested with a simulated EEPROM, not yet with a real sensor.
* Not done yet: a library of functions in flash, notifications that start the LLM, streaming answers.

## More

* [Assembly functions](docs/assembly.md)
* [Development](docs/development.md): add inputs, commands and boards, rate an LLM, run the tests
