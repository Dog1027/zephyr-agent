# Runs app/src/llm/llm_http.c on the PC against the fake server in run.py
cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(llm_http_test)

set(app_dir ${CMAKE_CURRENT_SOURCE_DIR}/../../app)
target_include_directories(app PRIVATE ${app_dir}/include)
target_sources(app PRIVATE src/main.c ${app_dir}/src/llm/llm_http.c ${app_dir}/src/llm/minijson.c)
