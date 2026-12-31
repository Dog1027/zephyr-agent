# Assembly functions

[Back to the README](../README.md)

The LLM writes a function in assembly if no other command can do the job, for example to get a value from a device without
a driver. **Numbers go in, one number comes out.** The board checks and assembles it. The LLM reads the complete manual with `function manual`; you can do so with `! function manual`.

## Commands

| Command | Effect |
| --- | --- |
| `function load <<EOF` … `EOF` | Checks the function and keeps its source. Nothing runs yet, but rules that use a function with this name go on with the new version at once |
| `function call NAME [NUMBER...]` | Runs it once and shows the result. The numbers are in `a0`, `a1`, … at first. A sensor value such as `temp.die_temp` is rounded |
| `rule create RULE when NAME -lt 20 do …` | Its result is a value in the condition, like that of a sensor: the rule runs it once per second |
| `rule create RULE every 1 do call NAME` | Runs it again and again, or as an action on any condition; numbers may follow |
| `function save NAME`, `function rm NAME` | Keeps it over a restart, deletes it. Rules keep the functions that they use by themselves |

## Format

```asm
.func   fan_control             # replaces a function with the same name

        lw   t0, ctx.button     # 1 if on
        beqz t0, stop
        li   a0, fan            # pin names are numbers
        li   a1, 1
        call set_pin
        ret
stop:
        li   a0, fan
        li   a1, 0
        call set_pin
        ret
```

* **Instructions**: a subset of RV32IM, plus `call`, and `fail N` to report an error. No stack or
  subroutines.
* **Name**: a verb and what it gives, such as `measure_distance_cm` or `send_pulses`. This is only a habit, not checked.
* **Result**: what is in `a0` at `ret`, a 32-bit integer. `fail N` ends the function without one.
* **Arguments**: a register from `a0` on that the function reads before it writes it is an argument. The board counts them and
  refuses a call with too few or too many numbers.
* **Registers**: `a0`–`a6`, `t0`–`t6`, and `zero` for reading. `call` only changes `a0`, the result.
* **Memory**: only by name. `ctx.time_ms` and all pins (`ctx.button` is 0 or 1,
  as it was at the start of the run) are read-only; `ctx.s0`–`ctx.s7` are 0
  at first and keep their values from run to run in a rule. All are 32-bit integers. Sensors with a driver are only for conditions and
  commands, not for functions.
* **Hardware**: only through firmware functions. `function call NAME NUMBER...` in the shell calls the same ones, except
  `set_pin`, `send_pulse_us`, `wait_us` and `notify_user`. All return a number, 0 if there is nothing to say.

| Function | Arguments | Result |
| --- | --- | --- |
| `set_pin` | pin, 1 on or 0 off | 0 |
| `read_pin` | pin | 1 on, 0 off |
| `notify_user` | number | 0 |
| `read_i2c0` | device, register, 1–3 bytes | value, first byte highest; -1 on error |
| `write_i2c0` | device, register, value, 0–3 bytes | 0; -1 on error |
| `read_i2c0_direct` | device, bytes to skip, 1–3 bytes | as `read_i2c0`, without sending a register |
| `wait_us` | microseconds | 0 |
| `send_pulse_us` | output pin, 1 or 0, µs | 0; the pin is on (1) or off (0) for so long, then the other way round |
| `measure_pulse_us` | input pin, 1 or 0, longest wait in µs | how long the next pulse is on (1) or off (0) in µs; -1 if there is none |
| `read_analog_mv` | GPIO number of an analog input | its voltage right now in mV, -1 if there is no such input |
| `read_time_us` | | time in microseconds, for differences |

The last part of the I2C names is the bus in the [devicetree](devicetree.md), so these three exist for every bus that is listed there.

For 16-bit commands, use the high byte as the register and the low byte as the value: `0x2400` is
`write_i2c0` with 0x24, 0x00 and 1 byte.

### Loops and fast signals

```asm
.func   send_pulses             # function call send_pulses 20: 20 pulses of 500 us
        mv   t0, a0             # the number
again:
        li   a0, led
        li   a1, 1
        li   a2, 500
        call send_pulse_us
        li   a0, 500
        call wait_us
        addi t0, t0, -1
        bgtz t0, again
        ret
```

* One run may take about **100 ms**, then it is stopped with an error. So an endless loop does no harm. The assembler
  adds three instructions in front of every jump back for this.
* While a function runs, no other thread does, but interrupts still come. Everything else waits, so keep it short.
* Measured on the ESP32-C6: a call of `set_pin` takes about 2 µs. While Wi-Fi was connected, 12,000 times
  `wait_us` with 500 µs and a `set_pin` took 508 to 527 µs each.
* `read_analog_mv` takes about 33 µs.
* The pin of `set_pin` and `send_pulse_us` must be set after the label, because it must be known in every round.

### Values for rules

A distance, for `rule create near when measure_distance_cm -lt 20 do pin led on else pin led off`:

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

A value from a device on I2C:

```asm
.func   read_humidity           # rule create dry when read_humidity -lt 40 do pin led on else pin led off
        li   a0, 0x50
        li   a1, 0x20
        li   a2, 2
        call read_i2c0
        bltz a0, bad
        li   t0, 100
        mul  a0, a0, t0         # 0 to 65535 is 0 to 100 %
        srli a0, a0, 16
        ret
bad:
        fail 1                  # no value
```

* The rule runs the function once per second in its own thread, also if several of its conditions use it. Another rule
  with the same function runs it on its own.
* It is like a sensor that does not answer: after 3 failures in a row there is no value, and the rule waits with its pins
  off. It goes on when there is one again.
* In conditions, functions get no numbers. One rule can use 2 functions, those of `call` included.

## What is checked

The board rejects a function with the line, the reason and a hint, and the LLM corrects it:

```
error: line 7 "call set_pin": UNINIT: set_pin needs 2 arguments, number 2 is not set
```

* Only known names, instructions and registers, with values in range
* The end is `ret`, `fail` or `j`, and loops are limited, so every run ends
* Registers are written before they are read, and all arguments of a call are set
* The pin for `set_pin` and `send_pulse_us` is a constant, set with `li` shortly before
* At most 128 instructions

This guarantees that a function stays within its limits, **not that its logic is right**. It is loaded without
asking, and `/debug` shows it. Protect dangerous hardware with hardware.

## Running

* Every rule has its own thread, which also runs the functions that it uses. While a function runs, no other rule does.
* A rule whose `call` fails 3 times in a row is stopped and its pins are switched off. The others go on.
* After a crash or a hang (watchdog, about 1 s) the board restarts and says which function it was. Saved rules
  are not started then.
* Up to 8 functions can be loaded, and up to 8 used in rules, with 2 KB each and 6 KB together, without comments. Only the source is stored, and
  it is checked and assembled again every time. The machine code is never stored.
