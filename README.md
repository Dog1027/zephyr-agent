# zephyr-agent: control hardware in plain language

[繁體中文](README.zh-TW.md)

Tell a microcontroller what you want in plain language, over its serial port. The board asks an LLM over
Wi-Fi, and the LLM works through a small shell **on the board**: it switches pins, talks to I2C devices
and sets up rules. If no command can do the job, it writes an assembly function, which the board itself
checks, assembles and runs from RAM. No reflashing, no external compiler, no software on the PC except a
serial terminal and an LLM server. It runs on Zephyr RTOS, see [Tested hardware](#tested-hardware).

```
> turn on the LED when it is above 40 degrees for 10 seconds, and off below 35
  $ rule create hot when temp.die_temp -gt 40 for 10 do pin led on else when temp.die_temp -lt 35 do pin led off
  ok: hot is active, also after a restart
Done. The LED turns on after 10 seconds above 40 °C, and off below 35 °C.
```

The LLM is told to answer in the language of the user.

## Quick start

You need one of the [tested boards](#tested-hardware) and an OpenAI-compatible LLM server **with tool calls** that accepts
connections from the local network.

1. Open the project in its dev container.
2. Check the port and flash settings in `justfile`, then build, flash and open the chat: `just run`. This is
   for the default board, with `chip=` after `just` for another one, such as `just chip=esp32c3 run`. Each board gets its own firmware, built from the same code.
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
| `/timezone +8` | Set the time zone, also `+5:30` |
| `/status` | Connection, sensor values, pins, rules and functions |
| `/clear` | Clear the conversation |
| `/debug on`, `raw`, `off` | Show what is sent to and received from the LLM |
| `/help` | List these inputs |
| `! COMMAND` | Run any command below except `function load` yourself, also without a connection |
| Ctrl-C | Cancel a request |
| anything else | Goes to the LLM |

## How it works

```
Serial terminal
   │ USB: chat text only
Board: chat, shell, whitelist, rules, assembler
   │ Wi-Fi: HTTP
LLM server (OpenAI-compatible)
```

1. The LLM is told to ask if something necessary is missing, such as a switch-off threshold, and otherwise to
   start at once. Small models often choose a value themselves instead.
2. For things to do now, it runs commands, looks at each result and decides on the next one.
3. For permanent behaviour, it makes a `rule`. This goes on without the LLM.
4. Only if that is not enough, it writes an assembly function. `function call` runs it once, and rules can use it.

The LLM is trusted to mean well, but not to make no mistakes. All checks and questions to the user are in
the firmware and do not depend on the LLM. Commands in the text of an answer are not run. Only if the LLM is
reminded of that and answers with nothing but a command again, the firmware takes it as a call. It also points out
if an answer changed nothing on the board.

## Commands

The LLM has a single tool, `shell`, with a single argument, `command`. It is the Zephyr shell of the
board, with commands of Zephyr and some that only this firmware has.

| Command | Purpose |
| --- | --- |
| `status` | Sensor values, time, pins, rules and functions |
| `led on DEVICE LED`, `led off DEVICE LED` | Zephyr's own command, switches an output right now. For example `led on leds 0`: the numbers count the child nodes of `gpio-leds` from 0. In rules, outputs have names |
| `gpio get DEVICE PIN`, `gpio set DEVICE PIN 0\|1` | Zephyr's command for single pins, for example `gpio get gpio0 9`. Off by default. With `CONFIG_GPIO_SHELL=y` it works with every pin of the chip, also with those of the flash and USB, see [From the devicetree to the LLM](docs/devicetree.md#properties) |
| `rule create NAME when ...`, `every ...`, `at ...`, `after ...` | Everything that happens later or goes on, see below. Kept over a restart |
| `rule test NAME ...` | The same, but only until the board restarts |
| `rule rm NAME`, `rule list` | Delete a rule, list all of them |
| `function load <<EOF` … `EOF` | Load an assembly function. **Loading always asks the user first** |
| `function call NAME [NUMBER...]` | Run a loaded function, or one of the firmware, once and show its result. Sensor values such as `temp.die_temp` can be used as numbers, rounded |
| `function save NAME`, `function rm NAME` | Keep a loaded one over a restart, delete it. Rules keep what they use by themselves |
| `function list` | All functions |
| `memory create NAME TEXT`, `memory rm NAME`, `memory list` | Long-term memory |
| `help`, `COMMAND -h` | All commands, and how to use one, as in every Zephyr shell. `rule manual` explains all of its language, `function manual` is the assembly manual |

A command that needs arguments shows how to use it if you enter it alone, for example `! rule`.

The `i2c` commands are those of Zephyr, for you and the LLM. `i2c0` is the bus:

| Command | Purpose |
| --- | --- |
| `i2c scan i2c0` | List the addresses that answer |
| `i2c read i2c0 ADDR REG [COUNT]`, `i2c read_byte i2c0 ADDR REG` | Read up to 32 bytes |
| `i2c write i2c0 ADDR REG [BYTE...]`, `i2c write_byte i2c0 ADDR REG BYTE` | Write, without a count. `REG` can be a 16-bit command such as `2400` |
| `i2c direct_read i2c0 ADDR [COUNT]` | Read without sending a register first |

* For the LLM, say that the device is on I2C, with its address and register. Zephyr takes
  arguments that are not numbers as 0.
* All numbers in `i2c` commands are hexadecimal. In `function call`, they are decimal, or hexadecimal with `0x`.
* The whitelist `allowed[]` in `app/src/shell.c` has the commands that can be used. `led` and `i2c` also
  only work with what is in the node `agent` of the devicetree. Each command brings its own help, which is also the
  description for the LLM.
* Pins marked `confirm` in the devicetree need a yes from the user each time `led` switches them on, and
  when a rule or function that uses them starts. Switching off needs none.
* While working on one request, the LLM cannot repeat a failed command unchanged, unless the board has changed
  since or the hardware did not answer.

### Rules

```
rule create night when temp.die_temp -gt 40 and button off do pin led on else pin led off
rule create cool  when temp.die_temp -gt 40 for 10 do pin led on else when temp.die_temp -lt 35 for 5 do pin led off
rule create heat  when temp.die_temp -gt 60 do pin led on else when temp.die_temp -gt 45 do pin led blink 200 else pin led off
rule create door  when button on do pin led on; sleep 30; pin led off
rule create lamp  when button on do pin led toggle
rule create warn  when temp.die_temp -gt 50 do notify it is hot
rule create flash every 10 do pin led on; sleep 2; pin led off
rule create bye   after 10m do pin led off
rule create water at 07:00,19:30 mon-fri do pin led on; sleep 30; pin led off
rule create lunch at 12:00 once do notify time for lunch
rule create dark  when clock -ge 22:00 or clock -lt 06:00 do pin led on else pin led off
```

* **Conditions** compare inputs with `-gt -ge -lt -le -eq -ne`, joined by `and` and `or`. Pins are `on` or `off`, and
  sensors are numbers such as `24.5`. The name of a loaded function stands for its result.
  `for` says how long the condition must have been true.
* **Actions**, separated by `;`, are `pin`, `sleep`, `notify TEXT` and `call FUNCTION [NUMBER...]`. They run once
  each time the condition gets true.
* **`else`** has the actions for when it is not true. With several cases, the first true one counts. Without `else`,
  running actions are finished, and start again if the condition gets true again.
* For another limit on the way back, use `else when`, as in `cool` above.
* **`at`** runs every day, on the given days, or `once`. `clock` is the time of the day in conditions. Both wait until the
  time is known: the board gets it over Wi-Fi (`pool.ntp.org`), and you set the time zone once with `/timezone +8`. There
  is no daylight saving time. Times that pass while the board is off are skipped.
* Times are in seconds, or for example `500ms`, `10m`, `2h`. Everything is checked every 10 ms, but
  sensors are read, and functions in conditions run, at most once per second.
* **Several rules may use the same pin: the last action counts.** `rule create` with the same name replaces a rule.
* `rule rm` deletes a rule and switches its pins off. A rule with `after` or `once` ends by itself and is then deleted.

### Sensor values

Every sensor with a Zephyr driver has the values that the driver provides, called `NAME.CHANNEL`. The chip temperature
`temp.die_temp` in °C and the voltage `analog0.voltage` in V come with every board, the latter for example for a light or soil
moisture sensor: `rule create dark when analog0.voltage -gt 2 do pin led on`. **Never connect more than 3.3 V.**

**Sensors on I2C or SPI** are best described in the devicetree, if Zephyr has a driver. A humidity sensor
called `room` then has `room.humidity` and `room.ambient_temp`, and neither you nor the LLM needs addresses or registers: see
[From the devicetree to the LLM](docs/devicetree.md).

Nothing is read in the background: only while a rule uses a sensor, and when you send a message or a command asks for its
values. If a sensor does not answer three times in a row, rules that use it wait with their pins off.

Without a driver, the `i2c` commands read and write such a device once. For a value in rules, it needs an
[assembly function](docs/assembly.md#values-for-rules).

### Notifications

`notify` in a rule, `call notify_user` in assembly, and rules that were stopped after errors report by themselves. The
user sees it at once, or after the current answer of the LLM; the LLM sees it with the next message. Notifications do **not** start the LLM.

### After a restart

Rules of `rule create` start again at every boot, with the functions that they use. Gone are:

* rules with `after`, because the board does not know how much time is left
* rules of `rule test`. To try something, tell the LLM that it is a test. If a rule with the same name was there before,
  it comes back with the restart or with `rule rm`. To keep the test instead, make it again with `rule create`.
* functions that you only run with `function call`, unless you keep them with `function save NAME`

If the board is off at the time of a rule with `once`, it happens at this time on the next day.

If a function crashed or hung, or the supply voltage was too low, the board does not start the saved rules the next
time and says so.

### Long-term memory

Keeps how you want things done, so that you need not explain it again. Enter it yourself or tell the LLM to
remember it; it does not do so unasked.

```
! memory create plants to water them, switch water_pump on for 5 seconds, only if door is closed
```

Up to 8 entries of 200 bytes, stored in flash and part of every request. If it is full, the oldest entry is
forgotten and shown. Entries written by the LLM can be wrong: it really saved something only if you see
`ok: remembered …`.

## Hardware

What is connected is described only in the devicetree, in the overlay of the board in `app/boards/`: the hardware as in
every Zephyr project, and in the node `agent` what the LLM may use of it. Then build and flash:

```dts
/ {
    outputs {
        compatible = "gpio-leds";               /* outputs */
        pump: pump { gpios = <&gpio0 18 GPIO_ACTIVE_HIGH>; };
    };

    switches {
        compatible = "gpio-keys";               /* inputs */
        door: door { gpios = <&gpio0 2 (GPIO_PULL_UP | GPIO_ACTIVE_LOW)>; };
    };

    agent {
        water-pump {                            /* water_pump in the chat */
            device = <&pump>;
            description = "Water pump";         /* for the LLM */
            confirm;                            /* ask before switching it on */
        };

        door {
            device = <&door>;
            description = "Door switch, on while the door is closed";
        };
    };
};
```

All outputs are off at boot. An input is 1 while it is on, otherwise 0, in conditions and functions; conditions
check it every 10 ms. By default, the LED, the button, the chip temperature, one analog input and the I2C bus are available. The pins that cannot be used are for
flash and USB.

**Analog inputs** are nodes with `compatible = "voltage-divider"`, from 0 to about 3.3 V. **Sensors** with a Zephyr
driver only need a node in `agent`. See [From the devicetree to the LLM](docs/devicetree.md) for examples of both.

For fast signals, `read_analog_mv` in assembly takes a sample in mV in about 33 µs.

**I2C**: 100 kHz, 3.3 V, on the pins in the table below. The bus is chosen in the same file. The internal pull-ups are only enough
for short wires.

### Tested hardware

| `chip` | Zephyr board | `led` | `button` (BOOT) | `analog0` | I2C SDA, SCL | Not usable |
| --- | --- | --- | --- | --- | --- | --- |
| `esp32c6` (default) | `xiao_esp32c6/esp32c6/hpcore` | GPIO15 | GPIO9 | GPIO0 (D0) | GPIO22, GPIO23 | GPIO12–13, 24–30 |
| `esp32c3` | `esp32c3_devkitc/esp32c3`, also for modules with an LED on GPIO8 | GPIO8 | GPIO9 | GPIO0 | GPIO1, GPIO3 | GPIO12–19 |

On both chips, channel N of the analog inputs is GPIO N. Possible are GPIO0–6 on the ESP32-C6 (D0–D2 are free on the XIAO, GPIO3
is for its antenna) and GPIO0–4 on the ESP32-C3, except the I2C pins.

## Assembly functions

If the commands are not enough, the LLM writes a function like this one: numbers go in, one number comes out. The board
shows it to you and asks before it loads it. `function call measure_distance_cm` then runs it once and shows the result. In the
condition of a rule, its name is like a sensor, and the rule runs it once per second:
`rule create near when measure_distance_cm -lt 20 do pin led on else pin led off`.

```asm
.func   measure_distance_cm     # ultrasonic sensor HC-SR04, TRIG at d2, ECHO at d3
        li   a0, d2             # trigger: a pulse of 10 us
        li   a1, 1
        li   a2, 10
        call send_pulse_us
        li   a0, d3
        li   a1, 1
        li   a2, 30000          # wait for the echo, 30 ms at most
        call measure_pulse_us
        bltz a0, bad
        li   t0, 58             # sound needs 58 us per cm, there and back
        div  a0, a0, t0         # a0 is the result
        ret
bad:
        fail 1                  # no echo: no result
```

The board only accepts functions that stay within their limits: known names only, at most 128 instructions and
about 100 ms for one run, even with an endless loop. It **cannot know whether the logic is right**, so protect dangerous hardware with hardware. Up to
12 rules are active at the same time. If a function keeps failing, a rule that calls it is stopped, and one with it in the
condition waits. After a crash or a hang, the board restarts.

See [Assembly functions](docs/assembly.md) for the format, the checks and how functions run.

## Limits

* **HTTP only**, without encryption or API key: use it only in a network you trust. Others in it could read the
  chat or pretend to be the LLM. For cloud models, run a proxy such as LiteLLM, Caddy or nginx in the local
  network that adds HTTPS and the API key.
* **After a restart, all rules of `rule create` are active again**, also those that switch pins with `confirm`. Rules go on while the LLM or Wi-Fi is down.
* **Small models often get assembly functions wrong**, for example the formula from a pulse to a distance. A model with 9B
  parameters is good enough for most commands and rules. Compare the result of `function call` with reality before you use a
  function in a rule.
* I2C devices, external sensors and the function above are only tested in a simulation, not yet with real hardware.
* Not done yet: notifications that start the LLM, streaming answers.

## More

* [Assembly functions](docs/assembly.md)
* [From the devicetree to the LLM](docs/devicetree.md): add pins and sensors, and how the LLM learns about them
* [Development](docs/development.md): add inputs, commands and boards, rate an LLM, run the tests
