cmake_minimum_required(VERSION 3.20.0)

option(RUNTIME_COMBO_RPC_HOST_TEST "Build the standalone runtime combo RPC test" OFF)

if(NOT RUNTIME_COMBO_RPC_HOST_TEST)
  message(FATAL_ERROR "This fixture currently supports host tests only")
endif()

project(runtime_combo_rpc_host C)
enable_testing()

add_executable(runtime_combo_rpc_host
  src/main.c
  ${CMAKE_CURRENT_LIST_DIR}/../../src/studio/custom_handler.c
)
target_compile_definitions(runtime_combo_rpc_host PRIVATE
  RUNTIME_COMBO_RPC_HOST_TEST
  RUNTIME_COMBO_STORAGE_HOST_TEST
  CONFIG_ZMK_RUNTIME_COMBOS_MAX_COUNT=4
)
target_include_directories(runtime_combo_rpc_host PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}/include
  ${CMAKE_CURRENT_LIST_DIR}/../../include
)

add_test(NAME runtime_combo_rpc_host COMMAND runtime_combo_rpc_host)
