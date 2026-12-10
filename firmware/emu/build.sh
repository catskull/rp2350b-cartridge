#!/bin/sh
# Build the mGB cart Game Boy emulator. Output: build/mgb_emu.uf2
#   ./build.sh                  the default game (roms/libbet.gb, downloaded: Libbet and the Magic Floor, zlib)
#   ./build.sh path/to/game.gb  another game (DMG; ROM only, MBC1, MBC2, MBC3, MBC5)
# Flash: open the console at 1200 baud (BOOTSEL), or hold BOOTSEL while plugging in; copy the UF2.
set -e
cd "$(dirname "$0")"
export PICO_SDK_PATH="${PICO_SDK_PATH:-$HOME/code/sdks/pico-sdk}"
export PICO_TOOLCHAIN_PATH="${PICO_TOOLCHAIN_PATH:-$HOME/code/sdks/arm-gnu-toolchain-15.3.rel1}"
git submodule update --init Peanut-GB
GAME="${1:-roms/libbet.gb}"
if [ ! -f roms/libbet.gb ] && [ "$GAME" = roms/libbet.gb ]; then
    mkdir -p roms
    curl -fsSL -o roms/libbet.gb https://github.com/pinobatch/libbet/releases/download/v0.08/libbet.gb
fi
GAME="$(cd "$(dirname "$GAME")" && pwd)/$(basename "$GAME")"
gbrom/build.sh                              # the native display ROM
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DGAME_ROM="$GAME"
cmake --build build -j
echo "UF2: $(pwd)/build/mgb_emu.uf2 (game: $GAME)"
