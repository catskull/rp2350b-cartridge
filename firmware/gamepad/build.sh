#!/bin/sh
# Build the mGB cart gamepad firmware (USB speaker + game controller). Output: build/mgb_gamepad.uf2
# Flash: hold BOOTSEL on the module, plug USB, copy the UF2 to the RP2350 drive (or 1200 baud touch the console).
set -e
cd "$(dirname "$0")"
export PICO_SDK_PATH="${PICO_SDK_PATH:-$HOME/code/sdks/pico-sdk}"
export PICO_TOOLCHAIN_PATH="${PICO_TOOLCHAIN_PATH:-$HOME/code/sdks/arm-gnu-toolchain-15.3.rel1}"
gbrom/build.sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
echo "UF2: $(pwd)/build/mgb_gamepad.uf2"
