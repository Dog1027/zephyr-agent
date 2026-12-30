# From the devicetree to the LLM

[Back to the README](../README.md)

What is connected to the board is described in one place, the devicetree. You add a node there, build and flash. The C
code, the shell commands, the assembler and what the LLM is told all follow from it. There is no second list to keep up
to date.

```
app/boards/<board>.overlay      you describe the hardware here
        |  build
        v
pins[], inputs[]                tables in the firmware
        |
        +--> shell:      pin water_pump on, rule ... when light -gt 2000 ...
        +--> assembler:  li a0, water_pump     lw t0, ctx.light
        +--> LLM:        names and descriptions once, the current values with every message
```

| Node | For | In the chat |
| --- | --- | --- |
| `agent-pins` | Digital outputs and inputs | `pin`, conditions with `on` and `off` |
| `agent-analog` | Voltages from 0 to about 3300 mV | Conditions with numbers |
| `agent-sensors` | Sensors with a Zephyr driver | Conditions with numbers |
| `agent-i2c` | The bus for I2C devices without a node | `i2c`, `input` |

The LLM can only use what is listed there. It has no access to other GPIOs.

## Example

A pump at GPIO18 (D10 on the XIAO ESP32C6), a door switch at GPIO2 (D2) and a light sensor at GPIO1 (D1):

```dts
/ {
    agent-pins {
        water-pump {
            gpios = <&gpio0 18 GPIO_ACTIVE_HIGH>;
            description = "Water pump for the plants";
            confirm;
        };

        door {
            gpios = <&gpio0 2 (GPIO_PULL_UP | GPIO_ACTIVE_LOW)>;
            description = "Door switch, on while the door is closed";
            input;
        };
    };

    agent-analog {
        light {
            io-channels = <&adc0 1>;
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

**`agent-pins`**, see [agent-pins.yaml](../app/dts/bindings/agent-pins.yaml):

| Property | Meaning |
| --- | --- |
| Node name | The name everywhere else. `-` becomes `_`: `water-pump` is `water_pump`. Up to 23 characters |
| `gpios` | The pin: the GPIO, and the level that means on: `GPIO_ACTIVE_HIGH` or `GPIO_ACTIVE_LOW`. For inputs, also `GPIO_PULL_UP` or `GPIO_PULL_DOWN` if nothing outside sets the level |
| `device` | Instead of `gpios`: a node that already describes the pin, see below |
| `description` | For the LLM, see below |
| `confirm` | The firmware asks the user each time the pin is to be switched on by `pin`, and when a rule or function that uses it is started |
| `input` | The pin is only read. Without it, the pin is an output that is off at boot |

**What the board already describes** is only pointed to, so the GPIO and its polarity are written once. This is the LED of
the XIAO ESP32C6, whose node `yellow_led` comes from Zephyr:

```dts
led {
    device = <&yellow_led>;
    description = "On-board LED";
};
```

This works for every node with the property `gpios`, such as the children of `gpio-leds` and `gpio-keys`. If it has several
GPIOs, the first one is used. A pin needs either `device` or `gpios`, not both. Nodes of the board that `agent-pins` does not mention
stay hidden from the LLM, for example the antenna switch of the XIAO.

Overlays add to a node, they do not replace it. To use another pin for a node that has `device`, delete that first:

```dts
/ {
    agent-pins {
        led {
            /delete-property/ device;
            gpios = <&gpio0 18 GPIO_ACTIVE_HIGH>;
            description = "LED strip";
        };
    };
};
```

**`agent-analog`**, see [agent-analog.yaml](../app/dts/bindings/agent-analog.yaml):

| Property | Meaning |
| --- | --- |
| Node name | As above |
| `io-channels` | The ADC and its channel. The channel also needs a `channel@N` node in `&adc0`, as in the example |
| `description` | For the LLM |

On the ESP32-C3 and C6, ADC channel N is GPIO N: 0–4 on the C3, 0–6 on the C6. **Never connect more than 3.3 V.**

**`agent-sensors`**, see [agent-sensors.yaml](../app/dts/bindings/agent-sensors.yaml), is for sensors on I2C, SPI or any other
bus. Zephyr's driver talks to the sensor, and the LLM only sees a name with a value, like `temp`. This is a
humidity and temperature sensor SHT31:

```dts
&i2c0 {
    sht31: sht3xd@44 {
        compatible = "sensirion,sht3xd";
        reg = <0x44>;
    };
};

/ {
    agent-sensors {
        compatible = "agent-sensors";

        humidity {
            sensor = <&sht31>;
            channel = "humidity";
            unit = "%";
            description = "humidity in the room";
        };

        room_temp {
            sensor = <&sht31>;
            channel = "ambient_temp";
            scale = <10>;
            unit = "x 0.1 C";
            description = "temperature of the room in 0.1 degrees Celsius: 235 is 23.5 degrees";
        };
    };
};
```

| Property | Meaning |
| --- | --- |
| Node name | As above |
| `sensor` | The node of the sensor. Its `compatible` selects the driver, see [Zephyr's list](https://docs.zephyrproject.org/latest/build/dts/api/bindings.html) |
| `channel` | What to read: a [sensor channel](https://docs.zephyrproject.org/latest/hardware/peripherals/sensor/index.html) in lower case, without `SENSOR_CHAN_` |
| `scale` | Values are whole numbers. With 10, they are in tenths. 1 if it is missing |
| `unit` | Of the result, for the LLM and `status` |
| `description` | For the LLM. Explain the scale if there is one |

Each value is read once per second. If that fails three times in a row, `status` shows `cannot be read`, and rules with this
value in a condition wait with their pins off. Drivers that need long for a value delay the other inputs.

**`status = "disabled"`** hides a node completely, as usual in Zephyr, for example the button of the board in an overlay of
your own:

```dts
/ {
    agent-pins {
        button {
            status = "disabled";
        };
    };
};
```

**`agent-i2c`**, see [agent-i2c.yaml](../app/dts/bindings/agent-i2c.yaml), only has the bus:

```dts
agent-i2c {
    compatible = "agent-i2c";
    bus = <&i2c0>;
};
```

Without this node, the firmware has no I2C commands. The pins and the speed belong to the node of the bus, here `&i2c0`.
With it, the user can use a device without a node, but has to say that it is on I2C, and its address and registers:
"read 2 bytes from register 40 of the I2C device 50". The descriptions of the `i2c` commands tell the LLM not to use them otherwise. It is not made for more than
that: a sensor that is used regularly belongs into `agent-sensors`.

Pins and analog inputs need different names. The build stops with a message if a GPIO is used twice, is used as a pin and
as an analog input, or belongs to the flash or USB. All pins must be of the same GPIO controller, and all
analog inputs of the same ADC. The build does not check the I2C pins and those that select the boot mode: see the
comments in the overlays.

## How to write a description

It is the only thing the LLM knows about the pin, so it decides whether the LLM picks the right one. A few English
words are enough, whatever language the user speaks.

* **What it is**, in the words a user would use: "Water pump for the plants", not "Relay 2".
* **What on means** for an input: "on while the door is closed". Otherwise the LLM has to guess.
* **What a higher value means** for a number: "higher when it is dark". The unit is added automatically.
* **The label on the board**, if users will say "the sensor at D1". The GPIO number is added for pins, but not for
  analog inputs.
* No instructions. For dangerous outputs, use `confirm`: the firmware enforces it, a description does not.

## What the LLM gets

The system prompt has one line for each name, whatever it is and however it is connected. With the example, on the simulated board of the tests:

```
What is connected, with the names for commands and conditions. Use what fits the user's words best; if nothing does, tell the
user that it is not set up:
- temp: chip temperature. Input, a number in C
- analog0: voltage at pin D0 (GPIO0), 0 to 3300, only useful if something is connected. Input, a number in mV
- light: light sensor at pin D1 (GPIO1), higher when it is dark. Input, a number in mV
- co2: CO2 in the air of the room, higher when the air is bad. Input, a number in ppm
- clock: time of the day. Input, for example 18:30
- led: On-board LED. Output, on or off, GPIO8
- water_pump: Water pump for the plants. Output, on or off, GPIO18. The firmware asks the user before switching it on
- button: Push button, on while it is pressed. Input, on or off, GPIO9
- door: Door switch, on while the door is closed. Input, on or off, GPIO2
```

In front of every message of the user, the firmware puts the output of `status`, so the LLM knows the values without
asking for them:

```
[temp: 25 C
analog0: 0 mV
light: 0 mV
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
! pin water_pump on
! rule create dark when light -gt 2000 do pin led on else when light -lt 1500 do pin led off
! rule create water when light -lt 1500 and door on for 60 do pin water_pump on; sleep 5; pin water_pump off
```

On and off always follow `gpios`: with `GPIO_ACTIVE_LOW`, `on` is the low level. Rules check pins every 10 ms, and analog inputs
are read every 100 ms, as the average of 16 samples. Sensors are read once per second.

**Assembly functions**: outputs are constants, and the values from the start of the run are in `ctx`:

```asm
.func   night_light             # LED on if it is dark and the door is closed
        lw   t0, ctx.light      # mV
        lw   t1, ctx.door       # 1 if on
        li   t2, 2000
        slt  a1, t2, t0
        and  a1, a1, t1
        li   a0, led
        call pin_set
        ret
```

For signals that change during a run, `call pin_get` and `call adc_read` read the pin again. See
[Assembly functions](assembly.md).

**C code** in the firmware uses the same tables and no GPIO numbers:

| Purpose | Use | File |
| --- | --- | --- |
| All pins, with name, description and GPIO | `pins[]`, `names_find_pin("water_pump")` | `names.h` |
| Switch and read them | `board_pin_set(gpio, on)`, `board_pin_is_on(gpio)` | `board.h` |
| All inputs with a number | `inputs[]`, `inputs_get(i, &value)` | `inputs.h` |
| A single sample | `board_sample_analog(gpio)` | `board.h` |

## Where it happens

| Step | File |
| --- | --- |
| Properties and their types | `app/dts/bindings/` |
| Nodes become `pins[]`, and the checks of the build | `app/src/names.c`, `app/src/board.c` |
| Analog and sensor nodes become lines of `INPUTS` | `app/include/inputs.h` |
| Pins and ADC are set up at boot | `board_init()` in `app/src/board.c` |
| Names in assembly | `names_env` in `app/src/names.c` |
| The system prompt | `write_hardware()` in `app/src/prompt.c` |
| The state before every message | `add_user_message()` in `app/src/agent.c`, `app/src/commands/status.c` |

For hardware that is none of these, add an input or a function in C: see
[Development](development.md).
