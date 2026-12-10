cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD mgb_core2350b2)
set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/../bringup/boards)
set(PICO_PLATFORM rp2350-arm-s)
include(pico_sdk_import.cmake)

project(mgb_emu C CXX ASM)
pico_sdk_init()

set(PGB ${CMAKE_CURRENT_LIST_DIR}/Peanut-GB)
set(DISPLAY_ROM ${CMAKE_CURRENT_LIST_DIR}/gbrom/build/native.gb CACHE FILEPATH "display ROM (gbrom/native.asm)" FORCE)
set(GAME_ROM ${CMAKE_CURRENT_LIST_DIR}/roms/libbet.gb CACHE FILEPATH "the game to emulate")
configure_file(gbrom.S.in ${CMAKE_CURRENT_BINARY_DIR}/gbrom.S @ONLY)
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/gbrom.S PROPERTIES OBJECT_DEPENDS "${DISPLAY_ROM};${GAME_ROM}")

add_executable(mgb_emu main.c ${PGB}/examples/sdl2/minigb_apu/minigb_apu.c ${CMAKE_CURRENT_BINARY_DIR}/gbrom.S)
target_include_directories(mgb_emu PRIVATE ${PGB} ${PGB}/examples/sdl2/minigb_apu ${CMAKE_CURRENT_LIST_DIR}/gbrom/build)
target_compile_definitions(mgb_emu PRIVATE ENABLE_SOUND=1 ENABLE_LCD=1 PEANUT_GB_12_COLOUR=0
                           MINIGB_APU_AUDIO_FORMAT_S16SYS=1 AUDIO_SAMPLE_RATE=32768 PICO_STACK_SIZE=0x1000)
pico_generate_pio_header(mgb_emu ${CMAKE_CURRENT_LIST_DIR}/../doom/src/gbbus.pio)
target_link_libraries(mgb_emu pico_stdlib hardware_adc hardware_pwm hardware_pio hardware_dma
                      hardware_watchdog)
pico_enable_stdio_usb(mgb_emu 1)
pico_enable_stdio_uart(mgb_emu 0)
pico_add_extra_outputs(mgb_emu)
