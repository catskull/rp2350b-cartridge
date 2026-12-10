#!/bin/sh
# Build the emulator's native display ROM (needs RGBDS). Output: build/native.gb
set -e
cd "$(dirname "$0")"
mkdir -p build
python3 mklogo.py logo.txt build/logo.h       # the boot logo (main.c)
rgbasm -o build/native.o native.asm
rgblink -p 0xFF -o build/native.gb -n build/native.sym build/native.o
rgbfix -v -p 0xFF -t MGBEMU -m ROM -r 0 build/native.gb
echo "ROM: $(pwd)/build/native.gb"
