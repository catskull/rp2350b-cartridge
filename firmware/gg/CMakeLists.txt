cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD mgb_core2350b2)
set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/../bringup/boards)
set(PICO_PLATFORM rp2350-arm-s)
include(pico_sdk_import.cmake)

project(mgb_gg C CXX ASM)
pico_sdk_init()

set(SMS ${CMAKE_CURRENT_LIST_DIR}/pico-smsplus/smsplus)
set(DISPLAY_ROM ${CMAKE_CURRENT_LIST_DIR}/build/display.gb)
set(GAME_ROM "" CACHE FILEPATH "the Game Gear game (build.sh path/to/game.gg)")
configure_file(gbrom.S.in ${CMAKE_CURRENT_BINARY_DIR}/gbrom.S @ONLY)
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/gbrom.S PROPERTIES OBJECT_DEPENDS "${DISPLAY_ROM};${GAME_ROM}")

file(GLOB SMS_SRC ${SMS}/*.c ${SMS}/emu2413/emu2413.c)
add_executable(mgb_gg main.c hicolor.c ${SMS_SRC} ${CMAKE_CURRENT_BINARY_DIR}/gbrom.S)
target_include_directories(mgb_gg PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${SMS})
set_source_files_properties(${SMS_SRC} PROPERTIES COMPILE_OPTIONS "-w;-O2")   # (third-party: its warnings off)
target_compile_definitions(mgb_gg PRIVATE PICO_STACK_SIZE=0x1000
                           MB_SMS LSB_FIRST=0 NDEBUG)   # as pico-smsplus builds it (LSB_FIRST: Z80 register byte order)
pico_generate_pio_header(mgb_gg ${CMAKE_CURRENT_LIST_DIR}/../doom/src/gbbus.pio)
target_link_libraries(mgb_gg pico_stdlib pico_multicore hardware_adc hardware_pwm hardware_pio hardware_dma
                      hardware_watchdog hardware_sync)
pico_enable_stdio_usb(mgb_gg 1)
pico_enable_stdio_uart(mgb_gg 0)
pico_add_extra_outputs(mgb_gg)
