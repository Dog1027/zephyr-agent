cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})

project(app LANGUAGES C)

zephyr_include_directories(include)

target_sources(app PRIVATE
  src/board.c
  src/crash.c
  src/main.c
  src/names.c
  src/runtime.c
  src/rvasm.c
)

target_sources_ifdef(CONFIG_APP_HW_TEST app PRIVATE src/hwtest.c)
target_sources_ifdef(CONFIG_APP_SELFTEST app PRIVATE src/selftest.c)
