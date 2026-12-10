#!/bin/sh
# Build the Doom display ROM (needs RGBDS: brew install rgbds). Output: build/doom_gb.gb
set -e
cd "$(dirname "$0")"
mkdir -p build
rgbasm -I ../../testrom -o build/doom_gb.o doom_gb.asm
rgblink -t -p 0xFF -o build/doom_gb.gb -n build/doom_gb.sym build/doom_gb.o
rgbfix -v -c -p 0xFF -t DOOM -m ROM -r 0 build/doom_gb.gb
echo "ROM: $(pwd)/build/doom_gb.gb"
