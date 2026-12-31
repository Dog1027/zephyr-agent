# Commands and rules

[Back to the README](../README.md)

The LLM has a single tool, `shell`, with a single argument, `command`. It is the Zephyr shell of the
board, with commands of Zephyr and some that only this firmware has.

| Command | Purpose |
| --- | --- |
| `status` | Sensor values, time, pins, rules and functions |
| `led on DEVICE LED`, `led off DEVICE LED` | Zephyr's own command, switches an output right now. For example `led on leds 0`: the numbers count the child nodes of `gpio-leds` from 0. In rules, outputs have names |
| `gpio get DEVICE PIN`, `gpio set DEVICE PIN 0\|1` | Zephyr's command for single pins, for example `gpio get gpio0 9`. Off by default. With `CONFIG_GPIO_SHELL=y` it works with every pin of the chip, also with those of the flash and USB, see [From the devicetree to the LLM](devicetree.md#properties) |
| `rule create NAME when ...`, `every ...`, `at ...`, `after ...` | Everything that happens later or goes on, see below. Kept over a restart |
| `rule test NAME ...` | The same, but only until the board restarts |
| `rule rm NAME`, `rule list` | Delete a rule, list all of them |
| `function load <<EOF` … `EOF` | Check and load an assembly function |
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
* Every shell command in the firmware can be used, by you and the LLM. For more of Zephyr's commands, only their
  `CONFIG_` option is needed, see [Commands of Zephyr](devicetree.md#commands-of-zephyr). The firmware does not check
  their arguments: a wrong device can crash the board, which then restarts.
* While working on one request, the LLM cannot repeat a failed command unchanged, unless another command
  has succeeded since or the hardware did not answer.

## When the LLM makes mistakes

The LLM is trusted to mean well, but not to make no mistakes. The firmware checks rules and
functions itself, but asks nothing before it runs a command. Commands in the text of an answer are not run. Only if the LLM is
reminded of that and answers with nothing but a command again, the firmware takes it as a call. It also points out
if no command succeeded before an answer.

## Rules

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
* Up to 12 rules are active at the same time.
* `rule rm` deletes a rule and switches its pins off. A rule with `after` or `once` ends by itself and is then deleted.

## Sensor values

Every sensor with a Zephyr driver has the values that the driver provides, called `NAME.CHANNEL`. The chip temperature
`temp.die_temp` in °C and the voltage `analog0.voltage` in V come with every board, the latter for example for a light or soil
moisture sensor: `rule create dark when analog0.voltage -gt 2 do pin led on`. **Never connect more than 3.3 V.**

**Sensors on I2C or SPI** are best described in the devicetree, if Zephyr has a driver. A humidity sensor
called `room` then has `room.humidity` and `room.ambient_temp`, and neither you nor the LLM needs addresses or registers: see
[From the devicetree to the LLM](devicetree.md).

Nothing is read in the background: only while a rule uses a sensor, and when you send a message or a command asks for its
values. If a sensor does not answer three times in a row, rules that use it wait with their pins off.

Without a driver, the `i2c` commands read and write such a device once. For a value in rules, it needs an
[assembly function](assembly.md#values-for-rules).

## Notifications

`notify` in a rule, `call notify_user` in assembly, and rules that were stopped after errors report by themselves. The
user sees it at once, or after the current answer of the LLM; the LLM sees it with the next message. Notifications do **not** start the LLM.

## After a restart

Rules of `rule create` start again at every boot, with the functions that they use. Gone are:

* rules with `after`, because the board does not know how much time is left
* rules of `rule test`. To try something, tell the LLM that it is a test. If a rule with the same name was there before,
  it comes back with the restart or with `rule rm`. To keep the test instead, make it again with `rule create`.
* functions that you only run with `function call`, unless you keep them with `function save NAME`

If the board is off at the time of a rule with `once`, it happens at this time on the next day.

If a function crashed or hung, or the supply voltage was too low, the board does not start the saved rules the next
time and says so.

## Long-term memory

Keeps how you want things done, so that you need not explain it again. Enter it yourself or tell the LLM to
remember it; it does not do so unasked.

```
! memory create plants to water them, switch water_pump on for 5 seconds, only if door is closed
```

Up to 8 entries of 200 bytes, stored in flash and part of every request. If it is full, the oldest entry is
forgotten and shown. Entries written by the LLM can be wrong: it really saved something only if you see
`ok: remembered …`.
