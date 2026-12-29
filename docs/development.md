# Development

[Back to the README](../README.md)

## Extending

| To add | Change |
| --- | --- |
| Input, for example a sensor value | A read function and a line in `INPUTS` in `inputs.h` |
| Command | A file in `app/src/commands/` and a line in `allowed[]`; see `commands/commands.h` |
| Zephyr's own shell command | Its `CONFIG_` option and a line in `allowed[]` |
| Function for assembly programs | `calls.c` and a line in `CALLS` in `calls.h` |
| Other LLM API | `llm_request()` in `llm.h` |
| Other CPU | A folder in `app/src/isa/` that implements `isa.h`, selected in `app/CMakeLists.txt` |

## Another board

Another board needs an overlay and a `.conf` in `app/boards/`, and the settings in `justfile`. A new chip
also needs `app/src/port/<chip>/port.h` (see `board.h`) and a default for `APP_PORT` in `app/Kconfig`. The CPU
must be 32-bit RISC-V, unless you add an instruction set. If something is missing, the build says what.

## Connection to the LLM

* `POST /chat/completions` without streaming, and `GET /models`.
* Lost connections and temporary server errors are retried 3 times. Commands run only after a complete answer,
  so a retry never repeats an action.
* The conversation has 20 KB; the oldest turns are dropped.
* HTTPS on the board would need an estimated 40–50 KB of RAM, of which about 60 KB are free. A proxy saves this
  and keeps the API key off the board. Open it only to the local network and set a spending limit.

## Rating an LLM

Before you use a model or a changed prompt on the board, rate it on the PC:

```
just eval qwen3.5-dflash2:9b --repeat 3
```

This runs the real firmware in QEMU with the real LLM. `EXEC` means that nothing was executed, which the
prompt and firmware should prevent. `TASK` means that it did the wrong thing, which needs a better model. The
questions are in `tests/llm/eval.py`. To ask them in another language, pass a file such as
`--questions tests/llm/questions.zh-TW.json`.

## Tests

Run these in the dev container:

| Command | Tests | Board |
| --- | --- | --- |
| `just test-asm` | Assembler: compared with GNU as, invalid and random programs | no |
| `just test-json` | JSON code | no |
| `just test-http` | HTTP client with a fake server | no |
| `just test-qemu` | Function loop, and whole conversations with a scripted LLM | no |
| `just board-test selftest` | Function loop on the chip, including crashes | yes |
| `just board-test hwtest` | RAM, flash, temperature, BLE | yes |
