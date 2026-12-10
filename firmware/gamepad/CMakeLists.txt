cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD mgb_core2350b2)
set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/../bringup/boards)
set(PICO_PLATFORM rp2350-arm-s)
include(pico_sdk_import.cmake)

project(mgb_gamepad C CXX ASM)
pico_sdk_init()

set(BRINGUP ${CMAKE_CURRENT_LIST_DIR}/../bringup)
set(GB_ROM_FILE ${CMAKE_CURRENT_LIST_DIR}/gbrom/build/pad_gb.gb CACHE FILEPATH "gamepad ROM (built by build.sh)")
configure_file(gbrom.S.in ${CMAKE_CURRENT_BINARY_DIR}/gbrom.S @ONLY)
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/gbrom.S PROPERTIES OBJECT_DEPENDS "${GB_ROM_FILE}")

add_executable(mgb_gamepad main.c procon.c usb_descriptors.c ${BRINGUP}/usb_audio.c ${CMAKE_CURRENT_BINARY_DIR}/gbrom.S)
# this directory first: its tusb_config.h, not the bring-up one (usb_audio_desc.h comes from there)
target_include_directories(mgb_gamepad BEFORE PRIVATE ${CMAKE_CURRENT_LIST_DIR})
target_include_directories(mgb_gamepad PRIVATE ${BRINGUP})
pico_generate_pio_header(mgb_gamepad ${CMAKE_CURRENT_LIST_DIR}/../doom/src/gbbus.pio)
target_link_libraries(mgb_gamepad pico_stdlib pico_unique_id tinyusb_device hardware_adc hardware_pwm hardware_pio
                      hardware_dma hardware_watchdog)
target_compile_definitions(mgb_gamepad PRIVATE PICO_STACK_SIZE=0x1000)
pico_enable_stdio_usb(mgb_gamepad 1)
pico_enable_stdio_uart(mgb_gamepad 0)
pico_add_extra_outputs(mgb_gamepad)
