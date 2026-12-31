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
target_sources(app PRIVATE src/isa/${ISA}/fault.c)

# Everything about rules. The rest only knows include/rules.h.
if(CONFIG_APP_RULE)
  target_sources(app PRIVATE
    src/commands/rule.c
    src/rule.c
    src/rule_list.c
    src/rules.c
    src/runtime.c
  )
else()
  target_sources(app PRIVATE src/rules_none.c)
endif()

# What the LLM remembers. The rest only knows include/memory_list.h.
if(CONFIG_APP_MEMORY)
  target_sources(app PRIVATE src/commands/memory.c src/memory_list.c)
else()
  target_sources(app PRIVATE src/memory_none.c)
endif()

# Everything about assembly. The rest only knows include/functions.h.
if(CONFIG_APP_FUNCTION)
  target_sources(app PRIVATE
    src/builtins.c
    src/commands/function.c
    src/fasm.c
    src/fn_env.c
    src/function_list.c
    src/functions.c
    src/isa/${ISA}/asm.c
    src/isa/${ISA}/cpu.c
    src/isa/${ISA}/text.c
  )
else()
  target_sources(app PRIVATE src/functions_none.c)
endif()

target_sources(app PRIVATE
  src/agent.c
  src/board.c
  src/chat_config.c
  src/clock.c
  src/console.c
  src/crash.c
  src/devices.c
  src/events.c
  src/history.c
  src/llm_debug.c
  src/llm_tool.c
  src/menu.c
  src/minijson.c
  src/main.c
  src/inputs.c
  src/names.c
  src/prompt.c
  src/shell.c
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

# They become the list llm_help[] in src/shell.c
set(gen_dir ${ZEPHYR_BINARY_DIR}/include/generated)
file(MAKE_DIRECTORY ${gen_dir}/llm_help)
set(entries "")
foreach(command ${commands})
  generate_llm_text(${file_${command}} ${gen_dir}/llm_help/${command}.inc)
  string(APPEND entries "{ \"${command}\", (const char[]){\n#include \"llm_help/${command}.inc\"\n0 } },\n")
endforeach()
file(CONFIGURE OUTPUT ${gen_dir}/llm_help.inc CONTENT "${entries}" @ONLY)

# The system prompt, see src/prompt.c
file(MAKE_DIRECTORY ${gen_dir}/prompt)
foreach(name system memory)
  generate_llm_text(${CMAKE_CURRENT_SOURCE_DIR}/llm/prompt/${name}.txt ${gen_dir}/prompt/${name}.inc)
endforeach()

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
