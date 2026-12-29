cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})

project(app LANGUAGES C)

zephyr_include_directories(include)
target_include_directories(app PRIVATE src)

# What Zephyr does not know about the chip, see include/board.h
set(PORT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/port/${CONFIG_APP_PORT})
if(CONFIG_APP_PORT STREQUAL "" OR NOT EXISTS ${PORT_DIR}/port.h)
  message(FATAL_ERROR "No port for this chip: add src/port/<name>/port.h, see include/board.h, "
    "and select it with CONFIG_APP_PORT")
endif()
target_include_directories(app PRIVATE ${PORT_DIR})

# Instruction set of the functions, see include/isa.h
if(CONFIG_RISCV AND NOT CONFIG_64BIT)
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
  src/boot_list.c
  src/calls.c
  src/chat_config.c
  src/console.c
  src/crash.c
  src/events.c
  src/fasm.c
  src/history.c
  src/inputs.c
  src/llm_debug.c
  src/llm_tool.c
  src/menu.c
  src/minijson.c
  src/main.c
  src/memory_store.c
  src/names.c
  src/programs.c
  src/prompt.c
  src/runtime.c
  src/shell.c
)

# Commands of the LLM, see src/commands/commands.h
target_sources(app PRIVATE
  src/commands/boot.c
  src/commands/help.c
  src/commands/i2c.c
  src/commands/job.c
  src/commands/pin.c
  src/commands/program.c
  src/commands/remember.c
  src/commands/rule.c
  src/commands/sleep.c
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
