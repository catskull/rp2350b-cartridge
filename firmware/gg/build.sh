#!/bin/sh
# Build the mGB cart Game Gear emulator. Output: build/mgb_gg.uf2
#   ./build.sh path/to/game.gg      (a Game Gear ROM; a Master System one shows its middle 160x144)
# Flash: open the console at 1200 baud (BOOTSEL), or hold BOOTSEL while plugging in; copy the UF2.
set -e
cd "$(dirname "$0")"
export PICO_SDK_PATH="${PICO_SDK_PATH:-$HOME/code/sdks/pico-sdk}"
export PICO_TOOLCHAIN_PATH="${PICO_TOOLCHAIN_PATH:-$HOME/code/sdks/arm-gnu-toolchain-15.3.rel1}"
[ -n "$1" ] || { echo "usage: $0 path/to/game.gg"; exit 1; }
git submodule update --init pico-smsplus
GAME="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
../doom/gbrom/build.sh                      # the display ROM: Doom's hi-color frame display, retitled
mkdir -p build
cp ../doom/gbrom/build/doom_gb.gb build/display.gb
rgbfix -v -c -p 0xFF -t MGBGG -m ROM -r 0 build/display.gb
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DGAME_ROM="$GAME"
cmake --build build -j
echo "UF2: $(pwd)/build/mgb_gg.uf2 (game: $GAME)"
