cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})

project(app LANGUAGES C)

zephyr_include_directories(include)
target_include_directories(app PRIVATE src)

# What Zephyr does not know about the chip, see include/board.h
set(PORT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/hardware/port/${CONFIG_APP_PORT})
if(CONFIG_APP_PORT STREQUAL "" OR NOT EXISTS ${PORT_DIR}/port.h)
  message(FATAL_ERROR "No port for this chip: add src/hardware/port/<name>/port.h, see include/board.h, "
    "and select it with CONFIG_APP_PORT")
endif()
target_include_directories(app PRIVATE ${PORT_DIR})

# Instruction set of the functions, see src/function/isa.h
if(CONFIG_RISCV AND NOT CONFIG_64BIT)
  set(ISA riscv)
else()
  message(FATAL_ERROR "No instruction set for this CPU in src/function/isa/")
endif()
target_sources(app PRIVATE src/hardware/${ISA}/fault.c)

# Everything about rules. The rest only knows include/rules.h.
if(CONFIG_APP_RULE)
  target_sources(app PRIVATE
    src/commands/rule.c
    src/rule/rule.c
    src/rule/rule_list.c
    src/rule/rule_make.c
    src/rule/rules.c
    src/rule/runtime.c
  )
else()
  target_sources(app PRIVATE src/rule/rules_none.c)
endif()

# What the LLM remembers. The rest only knows include/memory_list.h.
if(CONFIG_APP_MEMORY)
  target_sources(app PRIVATE src/commands/memory.c src/memory/memory_list.c)
else()
  target_sources(app PRIVATE src/memory/memory_none.c)
endif()

# Everything about assembly. The rest only knows include/functions.h.
if(CONFIG_APP_FUNCTION)
  target_sources(app PRIVATE
    src/function/builtins.c
    src/commands/function.c
    src/function/fasm.c
    src/function/fn_env.c
    src/function/function_list.c
    src/function/function_load.c
    src/function/functions.c
    src/function/isa/${ISA}/asm.c
    src/function/isa/${ISA}/cpu.c
    src/function/isa/${ISA}/text.c
  )
else()
  target_sources(app PRIVATE src/function/functions_none.c)
endif()

target_sources(app PRIVATE
  src/chat/agent.c
  src/hardware/board.c
  src/chat/chat_config.c
  src/hardware/clock.c
  src/chat/console.c
  src/hardware/crash.c
  src/hardware/devices.c
  src/chat/events.c
  src/chat/history.c
  src/llm/llm_debug.c
  src/llm/llm_tool.c
  src/chat/menu.c
  src/llm/minijson.c
  src/main.c
  src/hardware/inputs.c
  src/hardware/names.c
  src/chat/prompt.c
  src/chat/shell.c
)

# Our own commands, see src/commands/commands.h
target_sources(app PRIVATE
  src/commands/status.c
)

# The texts in llm/ may have marks for what this firmware has, see llm/expand.py. Writes text as a list of numbers for C
# to inc.
set(LLM_HAS $<$<BOOL:${CONFIG_APP_RULE}>:rules> $<$<BOOL:${CONFIG_APP_FUNCTION}>:functions> $<$<BOOL:${CONFIG_APP_MEMORY}>:memory>)
function(generate_llm_text text inc)
  add_custom_command(OUTPUT ${inc}.txt
    COMMAND ${PYTHON_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/llm/expand.py ${text} ${inc}.txt ${LLM_HAS}
    DEPENDS ${text} ${CMAKE_CURRENT_SOURCE_DIR}/llm/expand.py ${AUTOCONF_H}
    COMMAND_EXPAND_LISTS)
  generate_inc_file_for_target(app ${inc}.txt ${inc})
endfunction()

# What the LLM should know about a command and its help does not say, such as examples: COMMAND.txt, in builtin/ for our own
# commands and in zephyr/ for those of Zephyr. Without one, the LLM only gets the help. Files in
# LLM_HELP_DIR, a folder of your own, are added and replace those with the same name.
file(GLOB files CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/llm/help/*/*.txt)
if(LLM_HELP_DIR)
  get_filename_component(dir ${LLM_HELP_DIR} ABSOLUTE BASE_DIR ${CMAKE_CURRENT_SOURCE_DIR})
  file(GLOB own_files CONFIGURE_DEPENDS ${dir}/*.txt)
  if(NOT own_files)
    message(FATAL_ERROR "LLM_HELP_DIR: there is no .txt file in ${dir}")
  endif()
endif()
set(commands "")
foreach(file ${files} ${own_files})
  get_filename_component(command ${file} NAME_WE)
  list(APPEND commands ${command})
  set(file_${command} ${file})
endforeach()
list(REMOVE_DUPLICATES commands)

# They become the list llm_help[] in src/chat/shell.c
set(gen_dir ${ZEPHYR_BINARY_DIR}/include/generated)
file(MAKE_DIRECTORY ${gen_dir}/llm_help)
set(entries "")
foreach(command ${commands})
  generate_llm_text(${file_${command}} ${gen_dir}/llm_help/${command}.inc)
  string(APPEND entries "{ \"${command}\", (const char[]){\n#include \"llm_help/${command}.inc\"\n0 } },\n")
endforeach()
file(CONFIGURE OUTPUT ${gen_dir}/llm_help.inc CONTENT "${entries}" @ONLY)

# The system prompt, see src/chat/prompt.c
file(MAKE_DIRECTORY ${gen_dir}/prompt)
foreach(name system memory)
  generate_llm_text(${CMAKE_CURRENT_SOURCE_DIR}/llm/prompt/${name}.txt ${gen_dir}/prompt/${name}.inc)
endforeach()

if(CONFIG_WIFI)
  target_sources(app PRIVATE src/llm/llm_http.c src/llm/chat_wifi.c)
else()
  target_sources(app PRIVATE src/llm/llm_serial.c)
endif()

target_sources_ifdef(CONFIG_APP_SELFTEST app PRIVATE
  src/function/fsim.c
  src/function/isa/${ISA}/sim.c
  src/selftest.c
)
