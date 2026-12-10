cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD mgb_core2350b2)
set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/boards)
set(PICO_PLATFORM rp2350-arm-s)
include(pico_sdk_import.cmake)

project(mgb_bringup C CXX ASM)
pico_sdk_init()

# Game Boy ROM served by the bus engine (build it first: ../testrom/build.sh)
set(GBROM ${CMAKE_CURRENT_LIST_DIR}/../testrom/build/cart_test.gb CACHE FILEPATH "32 KB no-mapper ROM to serve")
configure_file(gbrom.S.in ${CMAKE_CURRENT_BINARY_DIR}/gbrom.S @ONLY)
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/gbrom.S PROPERTIES OBJECT_DEPENDS ${GBROM})

add_executable(mgb_bringup main.c ${CMAKE_CURRENT_BINARY_DIR}/gbrom.S)
target_link_libraries(mgb_bringup pico_stdlib pico_multicore hardware_adc hardware_pwm hardware_uart)
pico_enable_stdio_usb(mgb_bringup 1)
pico_enable_stdio_uart(mgb_bringup 0)
pico_add_extra_outputs(mgb_bringup)
