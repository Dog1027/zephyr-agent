cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})

project(app LANGUAGES C)

zephyr_include_directories(include)

target_sources(app PRIVATE
  src/agent.c
  src/board.c
  src/chat_config.c
  src/console.c
  src/crash.c
  src/minijson.c
  src/main.c
  src/names.c
  src/runtime.c
  src/rvasm.c
  src/rvsim.c
  src/tools.c
)

if(CONFIG_WIFI)
  target_sources(app PRIVATE src/llm_http.c src/chat_wifi.c)
else()
  target_sources(app PRIVATE src/llm_serial.c)
endif()

target_sources_ifdef(CONFIG_APP_HW_TEST app PRIVATE src/hwtest.c)
target_sources_ifdef(CONFIG_APP_SELFTEST app PRIVATE src/selftest.c)
