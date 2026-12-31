# From the devicetree to the LLM

[Back to the README](../README.md)

What is connected to the board is described in one place, the devicetree. You add a node there, build and flash. The names
in rules, the assembler and what the LLM is told all follow from it. There is no second list to keep up
to date.

```
app/boards/<board>.overlay      you describe the hardware here
        |  build
        v
pins[], sensors[]               tables in the firmware
        |
        +--> shell:      led on outputs 0, rule ... when light.voltage -gt 2 ...
        +--> assembler:  li a0, water_pump     lw t0, ctx.door
        +--> LLM:        names and descriptions once, the current values with every message
```

The hardware is described as in every Zephyr project. One more node, `agent`, lists what the LLM may use of it, and what
Zephyr does not know: a description.

| `device` points to | What it is | In the chat |
| --- | --- | --- |
| A child of `gpio-leds` | An output, on or off. Also for pumps, relays and so on | `led`, actions `pin`, conditions with `on` and `off` |
| A child of `gpio-keys` | An input, on or off. Also for switches and motion sensors | Conditions with `on` and `off` |
| A `voltage-divider` | A sensor for a voltage from 0 to about 3.3 V, or more with resistors | Conditions with numbers |
| A sensor with a Zephyr driver | All values that the driver has | Conditions with numbers |
| An I2C controller | A bus, for devices without a driver | Command `i2c`, and functions in assembly |

The LLM can only use what is listed in `agent`. Everything else stays hidden, for example the antenna switch of the XIAO.

## Example

A pump at GPIO18 (D10 on the XIAO ESP32C6), a door switch at GPIO2 (D2) and a light sensor at GPIO1 (D1):

```dts
/ {
    /* The hardware, as usual in Zephyr. The names of these nodes do not matter. */
    outputs {
        compatible = "gpio-leds";
        pump: pump {
            gpios = <&gpio0 18 GPIO_ACTIVE_HIGH>;
        };
    };

    switches {
        compatible = "gpio-keys";
        door: door {
            gpios = <&gpio0 2 (GPIO_PULL_UP | GPIO_ACTIVE_LOW)>;
        };
    };

    light_adc: light-adc {
        compatible = "voltage-divider";
        io-channels = <&adc0 1>;
        output-ohms = <1>;              /* connected directly */
        skip-calibration;               /* the driver of the ESP32 cannot do it */
    };

    /* What the LLM may use. These names are the ones in the chat. */
    agent {
        water-pump {
            device = <&pump>;
            description = "Water pump for the plants";
        };

        door {
            device = <&door>;
            description = "Door switch, on while the door is closed";
        };

        light {
            device = <&light_adc>;
            description = "light sensor at pin D1 (GPIO1), higher when it is dark";
        };
    };
};

&adc0 {
    channel@1 {
        reg = <1>;
        zephyr,gain = "ADC_GAIN_1_4";
        zephyr,reference = "ADC_REF_INTERNAL";
        zephyr,acquisition-time = <ADC_ACQ_TIME_DEFAULT>;
        zephyr,resolution = <12>;
    };
};
```

Either add the nodes to the overlay of the board in `app/boards/`, or keep them in a file of your own, which is
added to it:

```sh
west build -p -b xiao_esp32c6/esp32c6/hpcore app -- -DEXTRA_DTC_OVERLAY_FILE="$PWD/my.overlay"
```

Do not connect a pump or motor to a GPIO directly: it needs a transistor, driver or relay.

## Properties

Of the child nodes of `agent`, see [agent.yaml](../app/dts/bindings/agent.yaml), which also has an example of each kind:

| Property | Meaning |
| --- | --- |
| Node name | The name everywhere else. `-` becomes `_`: `water-pump` is `water_pump`. Up to 23 characters |
| `device` | The node that describes the hardware, see the table above |
| `description` | For the LLM, see below |

If a node is wrong, the build stops and names it, for example `agent: device of button points to a disabled node`.

**What the board already describes** needs no new node. This is the LED of the XIAO ESP32C6, whose node `yellow_led` comes
from Zephyr:

```dts
agent {
    led {
        device = <&yellow_led>;
        description = "On-board LED";
    };
};
```

**Pins**: `gpios` has the GPIO and the level that means on, `GPIO_ACTIVE_HIGH` or `GPIO_ACTIVE_LOW`. For inputs, add
`GPIO_PULL_UP` or `GPIO_PULL_DOWN` if nothing outside sets the level. Outputs are off at boot.
An input is 1 while it is on, otherwise 0, in conditions and functions. Conditions check it every 10 ms.

**Voltages**: the channel in `io-channels` also needs a `channel@N` node in `&adc0`, as in the example. On the ESP32-C3 and
C6, ADC channel N is GPIO N: 0–4 on the C3, 0–6 on the C6, except the I2C pins. On the
XIAO, D0–D2 are free, and GPIO3 is for its antenna. **Never connect more than 3.3 V to a GPIO.** For more, use two
resistors, and the LLM gets the voltage before them. `output-ohms` is the one between the GPIO and GND, `full-ohms` is
both together:

```dts
battery_adc: battery-adc {
    compatible = "voltage-divider";
    io-channels = <&adc0 1>;
    output-ohms = <10000>;
    full-ohms = <20000>;
    skip-calibration;
};
```

**Sensors** can be on I2C, SPI or any other bus. Zephyr's driver talks to the sensor. `temp`, the chip temperature, is one as
well: see the overlay of the board. This is a humidity and temperature sensor SHT31:

```dts
&i2c0 {
    sht31: sht3xd@44 {
        compatible = "sensirion,sht3xd";
        reg = <0x44>;
    };
};

/ {
    agent {
        room {
            device = <&sht31>;
            description = "climate in the living room";
        };
    };
};
```

One node is enough for all its values. At boot, the firmware asks the driver which
[sensor channels](https://docs.zephyrproject.org/latest/hardware/peripherals/sensor/index.html) it has. Each is a value with the
name of the node and of the channel, here `room.humidity` in % and `room.ambient_temp` in degrees C. The units are fixed by Zephyr.
Numbers can have three decimals: `when room.ambient_temp -gt 23.5`.

The `compatible` of the sensor selects the driver, see
[Zephyr's list](https://docs.zephyrproject.org/latest/build/dts/api/bindings.html). A sensor is only read while a rule uses it, at most
once per second, and when a command or a message to the LLM needs it. If that fails three times in a row, `status` shows
`cannot be read`, and rules that use it wait with their pins off. A slow driver only delays the rules that use this sensor.

**In a file of your own**, you can also change what the board has. `status = "disabled"` hides a node, as usual in Zephyr,
and a new `device` replaces the old one:

```dts
/ {
    agent {
        button {
            status = "disabled";
        };

        led {
            device = <&strip>;
            description = "LED strip";
        };
    };
};
```

**An I2C bus** is listed like everything else. It gives assembly functions `read_i2c0`, `write_i2c0` and `read_i2c0_direct`, for
devices without a driver: such a [function](assembly.md#values-for-rules) makes a value for rules. Name the node like the label
of the bus, because the command `i2c` uses the label. The description says which pins it has, so that the LLM can tell the user.
The pins and the speed belong to the node of the bus, here `&i2c0`: 100 kHz and 3.3 V. The internal pull-ups are only enough for
short wires. Without a node in `agent`, there are no such functions, but the command `i2c` still reaches the bus.

```dts
agent {
    i2c0 {
        device = <&i2c0>;
        description = "I2C bus for sensors, SDA at pin D4 (GPIO22), SCL at pin D5 (GPIO23)";
    };
};
```

The build also stops if a GPIO is used twice, is used as a pin and as an analog input, or belongs to the flash or USB. All
pins must be of the same GPIO controller, and all analog inputs of the same ADC. The build does not check the I2C pins and
those that select the boot mode: see the comments in the overlays.

## Commands of Zephyr

The devicetree says what is connected, not which commands there are. That is part of the configuration: every shell command of
Zephyr in the firmware can be used, by you and the LLM, without changing any code. To add one, build with a file of your own:

```sh
echo CONFIG_DAC_SHELL=y > my.conf
west build ... -- -DEXTRA_CONF_FILE=$PWD/my.conf
```

The LLM is told the help of each command. **If that is not enough, add a text**: a file with the name of the command, for example
with the right device. It only explains and allows nothing. The texts of the project are in [app/llm/help/zephyr](../app/llm/help/zephyr). Put
yours in a folder of your own, where a file replaces the one of the project with the same name:

```sh
mkdir my_help && echo "Example: dac write_value dac0 0 128" > my_help/dac.txt
west build ... -- -DEXTRA_CONF_FILE=$PWD/my.conf -DLLM_HELP_DIR=$PWD/my_help
```

The texts of the project use the names `gpio0` and `i2c0`. If a board has others, replace the files for it.

| Option | Default | Command |
| --- | --- | --- |
| `CONFIG_LED_SHELL` | `y` | `led`: the outputs in `agent` |
| `CONFIG_I2C_SHELL` | `y` | `i2c`: every device on every I2C bus, for example to test a new one |
| `CONFIG_GPIO_SHELL` | `n` | `gpio`: every pin by its number, for example `gpio conf gpio0 4 o` and then `gpio set gpio0 4 1` |

Whoever switches a command on accepts what it can do:

* The firmware does not check the arguments, and Zephyr does not check all of them. A wrong device or number can crash the board,
  which then restarts.
* `gpio` also reaches the pins of the flash and USB. What `gpio conf` sets is gone after a restart. Rules and assembly functions
  only know the pins in `agent`.
* Commands that wait for a key, such as `gpio blink`, would stop the chat. Leave them out, as `prj.conf` does with
  `CONFIG_GPIO_SHELL_BLINK_CMD=n`.

## How to write a description

It is the only thing the LLM knows about the pin, so it decides whether the LLM picks the right one. A few English
words are enough, whatever language the user speaks.

* **What it is**, in the words a user would use: "Water pump for the plants", not "Relay 2".
* **What on means** for an input: "on while the door is closed". Otherwise the LLM has to guess.
* **What a higher value means** for a number: "higher when it is dark". The names of the values and their units are added
  automatically.
* **The label on the board**, if users will say "the sensor at D1". The GPIO number is added for pins, but not for
  analog inputs.
* No instructions, and no warnings: a description does not stop the LLM. Protect dangerous outputs with hardware.

## What the LLM gets

The system prompt has one line for each name, whatever it is and however it is connected. With the example, on the simulated board of the tests:

```
What is connected, with the names for commands and conditions. Use what fits the user's words best; if nothing does, tell the
user that it is not set up:
- clock: time of the day. Only for conditions, for example 18:30
- led: On-board LED. For conditions and actions, on or off, GPIO8. Commands: led on leds 0, led off leds 0
- water_pump: Water pump for the plants. For conditions and actions, on or off, GPIO18. Commands: led on outputs 0, led off outputs 0
- button: Push button, on while it is pressed. Only for conditions, on or off, GPIO9
- door: Door switch, on while the door is closed. Only for conditions, on or off, GPIO2
- temp: chip temperature. Only for conditions, a number: temp.die_temp in degrees C
- light: light sensor at pin D1 (GPIO1), higher when it is dark. Only for conditions, a number: light.voltage in V
- i2c0: I2C bus for sensors, SDA at GPIO1, SCL at GPIO3. Not for conditions. Commands: i2c scan i2c0. In functions: read_i2c0, write_i2c0, read_i2c0_direct
```

In front of every message of the user, the firmware puts the output of `status`, so the LLM knows the values without
asking for them:

```
[temp.die_temp: 25 degrees C
light.voltage: 1.234 V
uptime: 2 s
time: not known yet
pin led (GPIO8): off
pin water_pump (GPIO18): off
pin button (GPIO9): off
pin door (GPIO2): off
no rules are active]

hello
```

The LLM never sees the devicetree itself: it is long, and most of it has nothing to do with the task. Every pin and input
costs a few tokens in each request, so only add what is used.

To see the system prompt of your own board, enter `/debug raw` before a message: it shows the complete request as JSON.
`/debug on` only shows the new messages, with the state and the commands.

## Using it

**Commands and rules**, for the LLM and for you with `!`:

```
! led on outputs 0
! rule create dark when light.voltage -gt 2 do pin led on else when light.voltage -lt 1.5 do pin led off
! rule create water when light.voltage -lt 1.5 and door on for 60 do pin water_pump on; sleep 5; pin water_pump off
```

On and off always follow `gpios`: with `GPIO_ACTIVE_LOW`, `on` is the low level. Rules check pins every 10 ms, and read the
sensors that they use once per second. Without a rule, nothing is read in the background.

**Assembly functions**: outputs are constants, and the values from the start of the run are in `ctx`:

```asm
.func   door_light              # LED on while the door is closed
        lw   a1, ctx.door       # 1 if on
        li   a0, led
        call set_pin
        ret
```

For signals that change during a run, `call read_pin` and `call read_analog_mv` read the pin again. See
[Assembly functions](assembly.md).

**C code** in the firmware uses the same tables and no GPIO numbers:

| Purpose | Use | File |
| --- | --- | --- |
| All pins, with name, description and GPIO | `pins[]`, `names_find_pin("water_pump")` | `names.h` |
| Switch and read them | `board_pin_set(gpio, on)`, `board_pin_is_on(gpio)` | `board.h` |
| Values of sensors and pins | `devices_find_value("light.voltage")`, `devices_read(value, &milli)` | `devices.h` |
| A single sample | `board_sample_analog(gpio)` | `board.h` |

## Where it happens

| Step | File |
| --- | --- |
| Properties and their types | `app/dts/bindings/` |
| What kind a node is | `app/include/agent_node.h` |
| Nodes become `pins[]`, and the checks of the build | `app/src/hardware/names.c`, `app/src/hardware/board.c` |
| What each class can do in a rule, and reading sensors | `app/include/devices.h`, `app/src/hardware/devices.c` |
| Pins and ADC are set up at boot | `board_init()` in `app/src/hardware/board.c` |
| Names in assembly | `fn_env` in `app/src/function/fn_env.c` |
| The system prompt | `app/llm/prompt/system.txt`; the list of what is connected: `write_hardware()` in `app/src/chat/prompt.c` |
| The state before every message | `add_user_message()` in `app/src/chat/agent.c`, `app/src/commands/status.c` |

For hardware that is none of these, add a class or a function in C: see
[Development](development.md).
