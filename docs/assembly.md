# Assembly functions

[Back to the README](../README.md)

The LLM writes such a function if no other command can do the job, and runs it with `load`. The board checks and
assembles it. The LLM reads the complete manual with `man asm`; you can do so with `! man asm`.

## Format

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
* **Shared values**: after `.out humidity`, a function can write `ctx.humidity`, and all others, `rule` and `notify` can
  read it, see below.
* **Hardware**: only through firmware functions. `call NAME NUMBER...` in the shell calls the same ones, except
  `pin_set` and `notify`.

| Function | Arguments | Result |
| --- | --- | --- |
| `pin_set` | pin, 1 on or 0 off | |
| `pin_get` | pin | 1 on, 0 off |
| `notify` | number | |
| `i2c_read` | device, register, 1–3 bytes | value, first byte highest; -1 on error |
| `i2c_write` | device, register, value, 0–3 bytes | 0; -1 on error |
| `i2c_direct_read` | device, bytes to skip, 1–3 bytes | as `i2c_read`, without sending a register |

For 16-bit commands, use the high byte as the register and the low byte as the value: `0x2400` is
`i2c_write` with 0x24, 0x00 and 1 byte.

### Shared values

```asm
.func   sensor
.period 1000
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

* One function writes a value, all others can read it. There are at most 8, with names of up to 15 characters.
* Functions that read a value are only called while it has one. Otherwise they wait with their pins off: before it
  was first written, and after the function that writes it was removed or stopped.
* After a restart, saved functions start in the right order, but both must be saved.
* Without a calculation, the shell command `input` writes such a function for you.

## What is checked

The board rejects a program with the line, the reason and a hint, and the LLM corrects it:

```
error: line 7 "call pin_set": UNINIT: pin_set needs 2 arguments, number 2 is not set
```

* Only known names, instructions and registers, with values in range
* Jumps only go forward, and the end is `ret`, `fail` or `j`, so every call ends
* Registers are written before they are read, and all arguments of a call are set
* A pin and a shared value belong to one function at a time, and the pin for `pin_set` is a constant, set with `li` shortly before
* At most 128 instructions

This guarantees that a program stays within its limits, **not that its logic is right**. The user sees the
program before agreeing to it. Protect dangerous hardware with hardware.

## Running

* Up to 8 functions, 512 bytes each, called by one thread in rounds of 10 ms. Rules and blinking are such
  functions as well.
* A function that fails 3 times in a row is stopped and its pins are switched off. The others go on.
* After a crash or a hang (watchdog, about 1 s) the board restarts and says which function it was.
* Functions run from RAM. `save NAME` stores the source, without comments and at most 2 KB, and it is checked and
  assembled again at every boot. The machine code is never stored.
