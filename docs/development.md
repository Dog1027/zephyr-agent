# Development

[Back to the README](../README.md)

## Extending

| To add | Change |
| --- | --- |
| Pin, analog input or sensor with a Zephyr driver | A node in `agent`, see [From the devicetree to the LLM](devicetree.md) |
| Another kind of hardware | `agent_node.h`, and where the other kinds are used: `names.c`, `board.c`, `inputs.h` |
| Input that is always there | A read function and a line in `INPUTS` in `inputs.h` |
| Command | A file in `app/src/commands/` and a line in `allowed[]`; see `commands/commands.h` |
| Zephyr's own shell command | Its `CONFIG_` option and a line in `allowed[]`, with all its subcommands. If needed, a check before it, a line after its output and an example for its help: see `struct command_hook` in `commands/commands.h`, and `commands/i2c.c` |
| Built-in function, for `function call` and rules | `builtins.c` and a line in `BUILTINS` in `builtins.h`: numbers only, and it must not wait |
| Other LLM API | `llm_request()` in `llm.h` |
| Other CPU | A folder in `app/src/isa/` that implements `isa.h`, selected in `app/CMakeLists.txt` |

## Another board

The code is the same for all boards, and Zephyr selects the board: `west build -b <board>`, or `chip` in `justfile`.

1. An overlay in `app/boards/` with the node `agent`. The file name is that of the board, for
   chips with several clusters with the cluster, such as `xiao_esp32c6_hpcore.overlay`.
2. A line in `justfile`.
3. For a new chip, `app/src/port/<chip>/port.h` (see `board.h`) and a default for `APP_PORT` in `app/Kconfig`.
4. For chips that are not from Espressif, a `.conf` in `app/boards/` with the drivers. For Espressif chips, they are
   already set in `app/Kconfig`.

The CPU must be 32-bit RISC-V, unless you add an instruction set. If something is missing, the build says what. Run
`just board-test selftest` first: it shows whether code can run from RAM.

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

## Tests

Run these in the dev container. For the ESP32-C3, add `chip=esp32c3` after `just`:

| Command | Tests | Board |
| --- | --- | --- |
| `just test-asm` | Assembler: compared with GNU as, invalid and random functions | no |
| `just test-json` | JSON code | no |
| `just test-http` | HTTP client with a fake server | no |
| `just test-qemu` | Rules, and whole conversations with a scripted LLM | no |
| `just board-test selftest` | Rules and functions on the chip, including crashes | yes |
