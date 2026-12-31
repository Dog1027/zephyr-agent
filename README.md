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
Board: chat, shell, rules, assembler
   │ Wi-Fi: HTTP
LLM server (OpenAI-compatible)
```

1. The LLM is told to ask if something necessary is missing, such as a switch-off threshold, and otherwise to
   start at once. Small models often choose a value themselves instead.
2. For things to do now, it runs commands, looks at each result and decides on the next one.
3. For permanent behaviour, it makes a `rule`. This goes on without the LLM.
4. Only if that is not enough, it writes an assembly function. `function call` runs it once, and rules can use it.

The firmware checks rules and functions itself, but asks nothing before it runs a command, see
[When the LLM makes mistakes](docs/commands.md#when-the-llm-makes-mistakes).

## Commands

The LLM has a single tool: the Zephyr shell of the board. You can use the same commands, with `!` in front.

| Command | Purpose |
| --- | --- |
| `status` | Sensor values, time, pins, rules and functions |
| `led on leds 0`, `led off leds 0` | Switch an output right now |
| `i2c scan i2c0`, `i2c read ...`, `i2c write ...` | Talk to I2C devices |
| `rule create`, `test`, `rm`, `list` | Everything that happens later or goes on |
| `function load`, `call`, `save`, `rm`, `list` | Assembly functions |
| `memory create`, `rm`, `list` | What the LLM should always know, for example how you want things done |
| `help`, `COMMAND -h` | All commands, and how to use one |

More of Zephyr's commands only need their `CONFIG_` option, see [Commands of Zephyr](docs/devicetree.md#commands-of-zephyr).

### Rules

```
rule create cool  when temp.die_temp -gt 40 for 10 do pin led on else when temp.die_temp -lt 35 do pin led off
rule create door  when button on do pin led on; sleep 30; pin led off
rule create warn  when temp.die_temp -gt 50 do notify it is hot
rule create flash every 10 do pin led on; sleep 2; pin led off
rule create water at 07:00,19:30 mon-fri do pin led on; sleep 30; pin led off
```

* Rules go on without the LLM. **Those of `rule create` start again after a restart** (except with `after`), those of `rule test` do not.
* Every sensor with a Zephyr driver can be used in conditions, called `NAME.CHANNEL`, and so can the result of an assembly function.
* `notify` shows you a message at once. The LLM sees it with your next message, but is not started by it.
* For times of the day, set the time zone once with `/timezone`.

[Commands and rules](docs/commands.md) has all the details.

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
        };

        door {
            device = <&door>;
            description = "Door switch, on while the door is closed";
        };
    };
};
```

By default, the LED, the button, the chip temperature, one analog input and the I2C bus are available. All outputs are off at
boot. **Never connect more than 3.3 V to a pin.**

See [From the devicetree to the LLM](docs/devicetree.md) for analog inputs, and for sensors on I2C or SPI: with a Zephyr driver,
neither you nor the LLM needs addresses or registers.

### Tested hardware

| `chip` | Zephyr board | `led` | `button` (BOOT) | `analog0` | I2C SDA, SCL | Not usable |
| --- | --- | --- | --- | --- | --- | --- |
| `esp32c6` (default) | `xiao_esp32c6/esp32c6/hpcore` | GPIO15 | GPIO9 | GPIO0 (D0) | GPIO22, GPIO23 | GPIO12–13, 24–30 |
| `esp32c3` | `esp32c3_devkitc/esp32c3`, also for modules with an LED on GPIO8 | GPIO8 | GPIO9 | GPIO0 | GPIO1, GPIO3 | GPIO12–19 |

The pins that cannot be used are for flash and USB.

## Assembly functions

If the commands are not enough, for example for a device without a driver, the LLM writes a function: numbers go in, one number comes
out. The board checks and loads it without asking; `/debug` shows it. `function call measure_distance_cm` then runs it once,
and in a rule its name is like a sensor:

```
rule create near when measure_distance_cm -lt 20 do pin led on else pin led off
```

The board only accepts functions that stay within their limits, and stops one after about 100 ms, even in an endless loop. It
**cannot know whether the logic is right**, so protect dangerous hardware with hardware.

See [Assembly functions](docs/assembly.md) for this example, the format and the checks.

## Limits

* **HTTP only**, without encryption or API key: use it only in a network you trust. Others in it could read the
  chat or pretend to be the LLM. For cloud models, run a proxy such as LiteLLM, Caddy or nginx in the local
  network that adds HTTPS and the API key.
* **After a restart, all rules of `rule create` are active again**. Rules go on while the LLM or Wi-Fi is down.
* **Small models often get assembly functions wrong**, for example the formula from a pulse to a distance. A model with 9B
  parameters is good enough for most commands and rules. Compare the result of `function call` with reality before you use a
  function in a rule.
* I2C devices, external sensors and `measure_distance_cm` are only tested in a simulation, not yet with real hardware.
* Not done yet: notifications that start the LLM, streaming answers.

## More

* [Commands and rules](docs/commands.md): all commands, the language of rules, what is kept after a restart
* [Assembly functions](docs/assembly.md)
* [From the devicetree to the LLM](docs/devicetree.md): add pins and sensors, and how the LLM learns about them
* [Development](docs/development.md): add inputs, commands and boards, rate an LLM, run the tests
