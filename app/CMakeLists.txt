cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})

project(app LANGUAGES C)

zephyr_include_directories(include)
target_include_directories(app PRIVATE src)

# Instruction set of the functions, see include/isa.h
if(CONFIG_RISCV)
  set(ISA riscv)
else()
  message(FATAL_ERROR "No instruction set for this CPU in src/isa/")
endif()
target_sources(app PRIVATE
  src/isa/${ISA}/asm.c
  src/isa/${ISA}/cpu.c
  src/isa/${ISA}/text.c
)

target_sources(app PRIVATE
  src/agent.c
  src/board.c
  src/chat_config.c
  src/console.c
  src/crash.c
  src/fasm.c
  src/history.c
  src/inputs.c
  src/llm_debug.c
  src/llm_tool.c
  src/menu.c
  src/minijson.c
  src/main.c
  src/names.c
  src/prompt.c
  src/runtime.c
  src/shell.c
)

# Commands of the LLM, see src/commands/commands.h
target_sources(app PRIVATE
  src/commands/func.c
  src/commands/help.c
  src/commands/pin.c
  src/commands/rule.c
  src/commands/status.c
)

if(CONFIG_WIFI)
  target_sources(app PRIVATE src/llm_http.c src/chat_wifi.c)
else()
  target_sources(app PRIVATE src/llm_serial.c)
endif()

target_sources_ifdef(CONFIG_APP_HW_TEST app PRIVATE src/hwtest.c)
target_sources_ifdef(CONFIG_APP_SELFTEST app PRIVATE
  src/fsim.c
  src/isa/${ISA}/sim.c
  src/selftest.c
)
