#!/bin/sh
# Build the Game Boy Doom firmware for the mGB cart. Output: build/src/doom_tiny_gb.uf2
# Needs: pico-sdk, pico-extras, the ARM toolchain, RGBDS (brew install rgbds).
# Flash: hold BOOTSEL (or 1200 baud touch the console port), copy the UF2 to the RP2350 drive.
set -e
cd "$(dirname "$0")"
export PICO_SDK_PATH="${PICO_SDK_PATH:-$HOME/code/sdks/pico-sdk}"
export PICO_EXTRAS_PATH="${PICO_EXTRAS_PATH:-$HOME/code/sdks/pico-extras}"
export PICO_TOOLCHAIN_PATH="${PICO_TOOLCHAIN_PATH:-$HOME/code/sdks/arm-gnu-toolchain-15.3.rel1}"
git submodule update --init rp2040-doom
if git -C rp2040-doom apply --check ../patches/rp2040-doom-gameboy.patch 2>/dev/null; then
    git -C rp2040-doom apply ../patches/rp2040-doom-gameboy.patch
fi
./gbrom/build.sh
cmake -S rp2040-doom -B build -DCMAKE_BUILD_TYPE=MinSizeRel -DPICO_PLATFORM=rp2350-arm-s \
    -DPICO_BOARD=mgb_core2350b2 -DPICO_BOARD_HEADER_DIRS="$(pwd)/../bringup/boards" \
    -DPICO_SDK_PATH="$PICO_SDK_PATH" -DPICO_EXTRAS_PATH="$PICO_EXTRAS_PATH" -DDOOM_GB_DIR="$(pwd)"
cmake --build build -j --target doom_tiny_gb
echo "UF2: $(pwd)/build/src/doom_tiny_gb.uf2"
