# Development

[Back to the README](../README.md)

## Where things are

| Folder in `app/src/` | What |
| --- | --- |
| `commands/` | The commands that only this firmware has, one file each. Only the interface: arguments, results and explained errors |
| `rule/`, `function/`, `memory/` | What these commands do. Each can be [left out](#without-rules-assembly-or-memory) |
| `chat/` | The conversation: agent, prompt, history, console, menu, events, and the shell that runs all commands |
| `llm/` | The connection to the LLM, Wi-Fi and JSON |
| `hardware/` | Pins, sensors, values by name, clock and crashes; `port/` has what differs between chips |

A header that only one part needs is in its folder, and others name it with the folder, such as `rule/runtime.h`: only
`commands/` and the self-test do. All shared headers are in `app/include/`.

## Extending

| To add | Change |
| --- | --- |
| Pin, analog input or sensor with a Zephyr driver | A node in `agent`, see [From the devicetree to the LLM](devicetree.md) |
| Another class of hardware, for example dimmable lamps | `devices.h`, which says what each class can do in a rule; `devices.c` and `agent_node.h` |
| Command of this firmware | A file in `app/src/commands/` and a line in `app/CMakeLists.txt`; see `commands/commands.h`. If it does more than a few lines, that goes to a folder of its own |
| Zephyr's own shell command | No code: its `CONFIG_` option, and if needed a text for the LLM, see [Commands of Zephyr](devicetree.md#commands-of-zephyr) |
| Check, question or log for all commands | `shell_run()` in `app/src/chat/shell.c`: every command goes in and out there |
| What the LLM is told | `app/llm/prompt/system.txt` is the system prompt, `app/llm/help/` has examples and advice for commands: `builtin/` for our own, `zephyr/` for those of Zephyr. Then [rate the LLM](#rating-an-llm) |
| Built-in function, for `function call` and rules | In `app/src/function/`: `builtins.c` and a line in `BUILTINS` in `builtins.h`: numbers only, and it must not wait |
| Other LLM API | `llm_request()` in `llm.h` |
| Other CPU | A folder in `app/src/function/isa/` that implements `isa.h`, and `app/src/hardware/fault_<cpu>.c` that implements `fault.h`, selected in `app/CMakeLists.txt` |

## Another board

The code is the same for all boards, and Zephyr selects the board: `west build -b <board>`, or `chip` in `justfile`.

1. An overlay in `app/boards/` with the node `agent`. The file name is that of the board, for
   chips with several clusters with the cluster, such as `xiao_esp32c6_hpcore.overlay`.
2. A line in `justfile`.
3. For a new chip, `app/src/hardware/port/<chip>/port.h` (see `board.h`) and a default for `APP_PORT` in `app/Kconfig`.
4. For chips that are not from Espressif, a `.conf` in `app/boards/` with the drivers. For Espressif chips, they are
   already set in `app/Kconfig`.

The CPU must be 32-bit RISC-V, unless you add an instruction set. If something is missing, the build says what. Run
`just board-test selftest` first: it shows whether code can run from RAM.

## Without rules, assembly or memory

Three switches, called like the commands, leave out a part, and the LLM is not told about it. They can be combined; without all
three, only `status` and the commands of Zephyr are left. `status` has no switch: every message to the LLM starts with its output.

```sh
west build ... -- -DCONFIG_APP_RULE=n
west build ... -- -DCONFIG_APP_FUNCTION=n
west build ... -- -DCONFIG_APP_MEMORY=n
```

| Switch off | Leaves out | What is lost |
| --- | --- | --- |
| `CONFIG_APP_RULE` | The command `rule` | Everything that the board does later or by itself. Functions only run once, with `function call` |
| `CONFIG_APP_FUNCTION` | The command `function` | Values from devices without a driver in conditions, pulses in microseconds, and calculations |
| `CONFIG_APP_MEMORY` | The command `memory` | What the LLM should know in later conversations |

Saved memories stay in the flash, unused. Saved rules stay in the flash without being started: all of them without rules, and those that use a function without assembly.

This works because the rest of the firmware only knows one header of each:

| Part | Header | Without it | Only for the part itself |
| --- | --- | --- | --- |
| Rules | `rules.h` | `rules_none.c` | `rule.h`, `runtime.h`, `rule_list.h` |
| Assembly | `functions.h` | `functions_none.c` | `fasm.h`, `isa.h`, `builtins.h`, `function_exec.h` |
| Memory | `memory_list.h` | `memory_none.c` | `memory_list_add()`, `memory_list_remove()` |

What both need is in neither: values that can be read by name in `inputs.h`, notifications in `events.h`, the watchdog in `board.h`.
`just test-qemu` also builds and tests the firmware without rules, without assembly, and without all three. It fails too if a
header is used outside of its part, see `PRIVATE` in `tests/qemu/parts.py`.

In the texts in `app/llm/`, `{rules:A|B}` is A with rules and B without, and `{functions:A|B}` and `{memory:A|B}` the same for the others. A and B may
contain more marks; `app/llm/expand.py` fills them in during the build. In C, use `RULES_TEXT()` and `FUNCTIONS_TEXT()`.

## Connection to the LLM

* `POST /chat/completions` without streaming, and `GET /models`.
* Lost connections and temporary server errors are retried 3 times. Commands run only after a complete answer,
  so a retry never repeats an action.
* The conversation has 20 KB; the oldest turns are dropped.
* HTTPS on the board would need an estimated 40–50 KB of RAM, of which about 50 KB are free on the ESP32-C3. A proxy saves this
  and keeps the API key off the board. Open it only to the local network and set a spending limit.

## Rating an LLM

Before you use a model or a changed prompt on the board, rate it on the PC:

```
just eval qwen3.5-dflash2:9b
```

It asks the 8 most important questions, which takes about 3 minutes. Use `--all` for all of them, for example before a
release, and `--only rule,night` for some. It stops at once if the LLM server gives no answer.

This runs the real firmware in QEMU with the real LLM. `EXEC` means that nothing was executed, which the
prompt and firmware should prevent. `TASK` means that it did the wrong thing, which needs a better model. The
questions are in `tests/llm/eval.py`. To ask them in another language, pass a file such as
`--questions tests/llm/questions.zh-TW.json`.

## Two kinds of work

| | Texts for the LLM | Firmware |
| --- | --- | --- |
| Change | `app/llm/` | `app/src/`, `app/boards/` |
| Check | `just eval MODEL`, with a real LLM | `just test-qemu`, with a scripted one |

The tests of the firmware do not depend on the words in `app/llm/`: those that check a text use their own in
`tests/qemu/llm_help/`. The marks such as `{hardware}` in `system.txt` must stay.

## Tests

Run these in the dev container. For the ESP32-C3, add `chip=esp32c3` after `just`:

| Command | Tests | Board |
| --- | --- | --- |
| `just test-asm` | Assembler: compared with GNU as, invalid and random functions | no |
| `just test-json` | JSON code | no |
| `just test-http` | HTTP client with a fake server | no |
| `just test-qemu` | Rules, functions and commands, also without rules, assembly or memory, and whole conversations with a scripted LLM | no |
| `just board-test selftest` | Rules and functions on the chip, including crashes | yes |
