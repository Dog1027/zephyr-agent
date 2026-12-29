# ESP32-C3 LLM hardware agent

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
Done. The LED switches on above 65 °C and off below 60 °C.
```

Runs on the ESP32-C3 (RV32IMC, about 400 KB SRAM) with Zephyr RTOS. The LLM answers in the language of the user.

## Quick start

You need an ESP32-C3 board and an OpenAI-compatible LLM server **with tool calls** that accepts
connections from the local network.

1. Open the project in its dev container.
2. Check the board, port and flash settings in `justfile`, then build, flash and open the chat: `just run`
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
| `! COMMAND` | Run a shell command yourself, also without a connection |
| Ctrl-C | Cancel a request |
| anything else | Goes to the LLM |

## How it works

```
Serial terminal
   │ USB: chat text only
ESP32-C3: chat, shell, whitelist, assembler, function loop
   │ Wi-Fi: HTTP
LLM server (OpenAI-compatible)
```

1. If something necessary is missing, such as a switch-off threshold, the LLM asks. Otherwise it starts at once.
2. For things to do now, it runs commands, looks at each result and decides on the next one.
3. For permanent behaviour, it uses `pin blink`, `rule` or `notify`. These go on without the LLM.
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
| `notify INPUT -gt N` | Tell the user when an input gets above (`-gt`) or below (`-lt`) a limit |
| `i2c scan` | List the connected devices |
| `i2c read ADDR REG [COUNT]` | Read up to 32 bytes; up to 8 are also shown as decimal numbers |
| `i2c write ADDR REG [BYTE...]` | Write, without a count. `REG` can be a 16-bit command such as `2400` |
| `i2c direct_read ADDR [COUNT]` | Read without sending a register first |
| `sleep SECONDS` | Wait up to 60 s, for example for a measurement |
| `load <<EOF` … `EOF` | Run an assembly program. **Always asks the user first** |
| `kill NAME` | Remove a rule or function |
| `remember [NAME TEXT]`, `forget NAME` | Long-term memory; `remember` alone lists it |
| `help`, `man asm` | List of commands, assembly manual |

* All numbers in `i2c` commands are hexadecimal.
* The whitelist `allowed[]` in `app/src/shell.c` is the one check that all commands share. The help and the
  description for the LLM come from the same table.
* A new rule for a pin replaces the old one.
* Pins marked `confirm` in the devicetree always need a yes from the user, whatever command uses them.
* A command that failed is not run again unchanged, except if the hardware did not answer.

### Notifications

`notify`, `call notify` in assembly, and functions that were stopped after errors report by themselves. The
user sees it at once, the LLM with the next message. Notifications do **not** start the LLM.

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

**Pins** are defined only in the devicetree, `app/boards/esp32c3_devkitc.overlay`. Add a node, then build and
flash:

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

Only outputs are supported. All pins are off at boot. GPIO12–19 (flash and USB) cannot be used. By default,
only the LED on GPIO8 is available.

**I2C**: SDA = GPIO1, SCL = GPIO3, 100 kHz, 3.3 V, set in the same file. The internal pull-ups are only enough
for short wires.

### Extending

| To add | Change |
| --- | --- |
| Input, for example a sensor value | A read function and a line in `INPUTS` in `inputs.h` |
| Command | A file in `app/src/commands/` and a line in `allowed[]`; see `commands/commands.h` |
| Zephyr's own shell command | Its `CONFIG_` option and a line in `allowed[]` |
| Function for assembly programs | `calls.c` and a line in `CALLS` in `calls.h` |
| Other LLM API | `llm_request()` in `llm.h` |
| Other CPU | A folder in `app/src/isa/` that implements `isa.h`, selected in `app/CMakeLists.txt` |

**Another board** needs an overlay and a `.conf` in `app/boards/`, and the settings in `justfile`. A new chip
also needs `app/src/port/<chip>/port.h` (see `board.h`) and a default for `APP_PORT` in `app/Kconfig`. The CPU
must be 32-bit RISC-V, unless you add an instruction set. If something is missing, the build says what.

## Assembly functions

```asm
.func   fan_control             # replaces a function with the same name
.period 100                     # ms, a multiple of 10. Without it, the program runs once

        lw   t0, ctx.temp
        li   t1, 60
        blt  t0, t1, cool
        li   a0, fan            # pin names are numbers
        li   a1, 1
        call pin_set
        ret
cool:
        li   a0, fan
        li   a1, 0
        call pin_set
        ret
```

* **Instructions**: a subset of RV32IM, plus `call`, and `fail N` to report an error. No loops, stack or
  subroutines.
* **Registers**: `a0`–`a6`, `t0`–`t6`, and `zero` for reading. `call` only changes `a0`, the result.
* **Memory**: only by name. `ctx.time_ms`, `ctx.temp` and other inputs are read-only; `ctx.s0`–`ctx.s7` keep
  their values between calls. All are 32-bit integers. A program that runs once returns its results in them.
* **Hardware**: only through firmware functions.

| Function | Arguments | Result |
| --- | --- | --- |
| `pin_set` | pin, 1 on or 0 off | |
| `pin_get` | pin | 1 on, 0 off |
| `notify` | number | |
| `i2c_read` | device, register, 1–3 bytes | value, first byte highest; -1 on error |
| `i2c_write` | device, register, value, 0–3 bytes | 0; -1 on error |

### What is checked

The board rejects a program with the line, the reason and a hint, and the LLM corrects it:

```
error: line 7 "call pin_set": UNINIT: pin_set needs 2 arguments, number 2 is not set
```

* Only known names, instructions and registers, with values in range
* Jumps only go forward, and the end is `ret`, `fail` or `j`, so every call ends
* Registers are written before they are read, and all arguments of a call are set
* A pin belongs to one function at a time
* At most 128 instructions

This guarantees that a program stays within its limits, **not that its logic is right**. The user sees the
program before agreeing to it. Protect dangerous hardware with hardware.

### Running

* Up to 8 functions, 512 bytes each, called by one thread in rounds of 10 ms. Rules and blinking are such
  functions as well.
* A function that fails 3 times in a row is stopped and its pins are switched off. The others go on.
* After a crash or a hang (watchdog, about 1 s) the board restarts and says which function it was.
* Functions are only in RAM: **after a restart, none are loaded**.

## Connection

* HTTP only, without encryption or API key: use it only in a network you trust. Others in it could read the
  chat or pretend to be the LLM.
* Lost connections and temporary server errors are retried 3 times. Commands run only after a complete
  answer, so a retry never repeats an action.
* The conversation has 20 KB; the oldest turns are dropped. Functions go on while Wi-Fi is down.

**Cloud models** need a proxy in the local network, such as LiteLLM, Caddy or nginx, that adds HTTPS and the
API key:

```
board ──HTTP──> proxy ──HTTPS + key──> cloud LLM
```

This saves an estimated 40–50 KB of RAM, of which about 60 KB are free, and keeps the key off the board. Open
the proxy only to the local network and set a spending limit.

## Rating an LLM

Before you use a model or a changed prompt on the board, rate it on the PC:

```
just eval qwen3.5-dflash2:9b --repeat 3
```

This runs the real firmware in QEMU with the real LLM. `EXEC` means that nothing was executed, which the
prompt and firmware should prevent. `TASK` means that it did the wrong thing, which needs a better model. The
questions are in `tests/llm/eval.py`. To ask them in
another language, pass a file such as `--questions tests/llm/questions.zh-TW.json`.

## Tests

Run these in the dev container:

| Command | Tests | Board |
| --- | --- | --- |
| `just test-asm` | Assembler: compared with GNU as, invalid and random programs | no |
| `just test-json` | JSON code | no |
| `just test-http` | HTTP client with a fake server | no |
| `just test-qemu` | Function loop, and whole conversations with a scripted LLM | no |
| `just board-test selftest` | Function loop on the chip, including crashes | yes |
| `just board-test hwtest` | RAM, flash, temperature, BLE | yes |

## Not done yet

* I2C is tested with a simulated EEPROM, not yet with a real sensor
* Library of functions in flash
* Notifications that start the LLM
* Streaming answers, summarising long conversations
* HTTPS in the firmware (maybe)
