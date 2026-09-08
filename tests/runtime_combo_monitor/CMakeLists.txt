cmake_minimum_required(VERSION 3.20.0)

option(RUNTIME_COMBO_MONITOR_HOST_TEST "Build the standalone runtime combo monitor test" OFF)

if(NOT RUNTIME_COMBO_MONITOR_HOST_TEST)
  message(FATAL_ERROR "This fixture currently supports host tests only")
endif()

project(runtime_combo_monitor_host C)
enable_testing()

add_executable(runtime_combo_monitor_host
  src/main.c
  ${CMAKE_CURRENT_LIST_DIR}/../../src/runtime_combo_monitor.c
)
target_compile_definitions(runtime_combo_monitor_host PRIVATE
  RUNTIME_COMBO_MONITOR_HOST_TEST
  RUNTIME_COMBO_STORAGE_HOST_TEST
)
target_include_directories(runtime_combo_monitor_host PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}/../../include
)

add_test(NAME runtime_combo_monitor_host COMMAND runtime_combo_monitor_host)
