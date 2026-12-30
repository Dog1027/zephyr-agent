# Assembly functions

[Back to the README](../README.md)

The LLM writes a function in assembly if no other command can do the job. The board checks and assembles it. The LLM reads the complete manual with `function manual`; you can do so with `! function manual`.

## Commands

| Command | Effect |
| --- | --- |
| `function load <<EOF` … `EOF` | Checks the function, asks the user and keeps its source. Nothing runs yet |
| `function call NAME [NUMBER...]` | Runs it once. The numbers are in `ctx.s0`, `ctx.s1`, … at first, and what is there at the end is returned |
| `rule create RULE every 1 do call NAME` | Runs it again and again, or on any condition. A new version is used when the rule is made again |
| `function save NAME`, `function rm NAME` | Keeps it over a restart, deletes it. Rules keep the functions that they call by themselves |

## Format

```asm
.func   fan_control             # replaces a function with the same name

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

* **Instructions**: a subset of RV32IM, plus `call`, and `fail N` to report an error. No stack or
  subroutines.
* **Registers**: `a0`–`a6`, `t0`–`t6`, and `zero` for reading. `call` only changes `a0`, the result.
* **Memory**: only by name. `ctx.time_ms`, `ctx.temp`, other inputs and all pins (`ctx.button` is 0 or 1,
  as it was at the start of the run) are read-only; `ctx.s0`–`ctx.s7` keep
  their values from run to run in a rule. All are 32-bit integers.
* **Shared values**: after `.out humidity`, a function in a rule can write `ctx.humidity`, and all other functions and
  conditions can read it, see below.
* **Hardware**: only through firmware functions. `function call NAME NUMBER...` in the shell calls the same ones, except
  `pin_set` and `notify`.

| Function | Arguments | Result |
| --- | --- | --- |
| `pin_set` | pin, 1 on or 0 off | |
| `pin_get` | pin | 1 on, 0 off |
| `notify` | number | |
| `i2c_read` | device, register, 1–3 bytes | value, first byte highest; -1 on error |
| `i2c_write` | device, register, value, 0–3 bytes | 0; -1 on error |
| `i2c_direct_read` | device, bytes to skip, 1–3 bytes | as `i2c_read`, without sending a register |
| `delay_us` | microseconds | |
| `pulse_us` | pin, 1 or 0, longest wait in µs | how long the next pulse is on (1) or off (0) in µs; -1 if there is none |
| `adc_read` | GPIO number of an analog input | its voltage right now in mV, -1 if there is no such input |
| `time_us` | | time in microseconds, for differences |

For 16-bit commands, use the high byte as the register and the low byte as the value: `0x2400` is
`i2c_write` with 0x24, 0x00 and 1 byte.

### Loops and fast signals

```asm
.func   pulses                  # 20 pulses of 500 us
        li   t0, 20
again:
        li   a0, led
        li   a1, 1
        call pin_set
        li   a0, 500
        call delay_us
        li   a0, led
        li   a1, 0
        call pin_set
        li   a0, 500
        call delay_us
        addi t0, t0, -1
        bnez t0, again
        ret
```

* One run may take about **100 ms**, then it is stopped with an error. So an endless loop does no harm. The assembler
  adds three instructions in front of every jump back for this.
* While a function runs, no other thread does, but interrupts still come. Everything else waits, so keep it short.
* Measured on the ESP32-C6: a call of `pin_set` takes about 2 µs. While Wi-Fi was connected, 12,000 times
  `delay_us` with 500 µs and a `pin_set` took 508 to 527 µs each.
* The pin of `pin_set` must be set after the label, because it must be known in every round.

### Shared values

```asm
.func   sensor                  # rule create read every 1 do call sensor
.out    humidity                # this function provides ctx.humidity
        li   a0, 0x50
        li   a1, 0x20
        li   a2, 2
        call i2c_read
        bltz a0, bad
        li   t0, 100
        mul  a0, a0, t0         # 0 to 65535 is 0 to 100 %
        srli a0, a0, 16
        sw   a0, ctx.humidity
        ret
bad:
        fail 1                  # the value stays as it was
```

* There are at most 8, with names of up to 15 characters.
* Rules that read a value only run while it has one. Otherwise they wait with their pins off: before it was first
  written, and after the rule that provides it was stopped.
* Without a calculation, the shell command `input` writes such a function for you.

## What is checked

The board rejects a function with the line, the reason and a hint, and the LLM corrects it:

```
error: line 7 "call pin_set": UNINIT: pin_set needs 2 arguments, number 2 is not set
```

* Only known names, instructions and registers, with values in range
* The end is `ret`, `fail` or `j`, and loops are limited, so every run ends
* Registers are written before they are read, and all arguments of a call are set
* The pin for `pin_set` is a constant, set with `li` shortly before
* At most 128 instructions

This guarantees that a function stays within its limits, **not that its logic is right**. The user sees the
function before agreeing to it. Protect dangerous hardware with hardware.

## Running

* One thread runs all rules in rounds of 10 ms, and the functions that they call. `function call` in the shell runs a function
  right away, while the rules wait.
* A rule whose function fails 3 times in a row is stopped and its pins are switched off. The others go on.
* After a crash or a hang (watchdog, about 1 s) the board restarts and says which function it was. Saved rules
  are not started then.
* Up to 8 functions can be loaded, and up to 8 called in rules, with 2 KB each and 6 KB together, without comments. Only the source is stored, and
  it is checked and assembled again every time. The machine code is never stored.
