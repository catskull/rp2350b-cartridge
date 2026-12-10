#!/bin/sh
# Build the gamepad ROM (needs RGBDS: brew install rgbds). Output: build/pad_gb.gb
set -e
cd "$(dirname "$0")"
mkdir -p build
python3 mktiles.py build/tiles.bin
rgbasm -o build/pad_gb.o pad_gb.asm
rgblink -t -p 0xFF -o build/pad_gb.gb -n build/pad_gb.sym build/pad_gb.o
rgbfix -v -c -p 0xFF -t MGBPAD -m ROM -r 0 build/pad_gb.gb
echo "ROM: $(pwd)/build/pad_gb.gb"
