#!/bin/sh
# Build the mGB cart bring-up firmware. Output: build/mgb_bringup.uf2
# Flash: hold BOOTSEL on the module, plug USB (FPC adapter), copy the UF2 to the RP2350 drive.
set -e
cd "$(dirname "$0")"
export PICO_SDK_PATH="${PICO_SDK_PATH:-$HOME/code/sdks/pico-sdk}"
export PICO_TOOLCHAIN_PATH="${PICO_TOOLCHAIN_PATH:-$HOME/code/sdks/arm-gnu-toolchain-15.3.rel1}"
../testrom/build.sh
python3 ../mgbpatch/patch_mgb.py
python3 ../mgbpatch/patch_mgb.py --vin
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
echo "UF2: $(pwd)/build/mgb_bringup.uf2"
