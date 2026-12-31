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
  src/builtins.c
  src/chat_config.c
  src/clock.c
  src/console.c
  src/crash.c
  src/devices.c
  src/events.c
  src/fasm.c
  src/history.c
  src/llm_debug.c
  src/llm_tool.c
  src/menu.c
  src/minijson.c
  src/main.c
  src/memory_list.c
  src/names.c
  src/function_list.c
  src/prompt.c
  src/rule_list.c
  src/runtime.c
  src/shell.c
  src/rule.c
)

# Our own commands, one file each with the name of the command, see src/commands/commands.h. The LLM may use them all.
set(commands status rule function memory)
target_sources(app PRIVATE src/commands/common.c)
foreach(command ${commands})
  target_sources(app PRIVATE src/commands/${command}.c)
endforeach()

# Commands of Zephyr that the LLM may use: COMMAND.txt for each, with what its help does not say. Files in
# LLM_COMMANDS_DIR, a folder of your own, are added and replace those with the same name.
file(GLOB files CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/llm_commands/*.txt)
if(LLM_COMMANDS_DIR)
  get_filename_component(dir ${LLM_COMMANDS_DIR} ABSOLUTE BASE_DIR ${CMAKE_CURRENT_SOURCE_DIR})
  file(GLOB own_files CONFIGURE_DEPENDS ${dir}/*.txt)
  if(NOT own_files)
    message(FATAL_ERROR "LLM_COMMANDS_DIR: there is no .txt file in ${dir}")
  endif()
endif()
foreach(file ${files} ${own_files})
  get_filename_component(command ${file} NAME_WE)
  list(APPEND commands ${command})
  set(file_${command} ${file})
endforeach()
list(REMOVE_DUPLICATES commands)

# Both kinds become the list llm_commands[] in src/shell.c
set(gen_dir ${ZEPHYR_BINARY_DIR}/include/generated)
file(MAKE_DIRECTORY ${gen_dir}/llm_commands)
set(entries "")
foreach(command ${commands})
  set(text "")
  if(file_${command})
    generate_inc_file_for_target(app ${file_${command}} ${gen_dir}/llm_commands/${command}.inc)
    set(text "\n#include \"llm_commands/${command}.inc\"\n")
  endif()
  string(APPEND entries "{ \"${command}\", (const char[]){ ${text}0 } },\n")
endforeach()
file(CONFIGURE OUTPUT ${gen_dir}/llm_commands.inc CONTENT "${entries}" @ONLY)

if(CONFIG_WIFI)
  target_sources(app PRIVATE src/llm_http.c src/chat_wifi.c)
else()
  target_sources(app PRIVATE src/llm_serial.c)
endif()

target_sources_ifdef(CONFIG_APP_SELFTEST app PRIVATE
  src/fsim.c
  src/isa/${ISA}/sim.c
  src/selftest.c
)
