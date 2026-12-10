#!/bin/sh
# Build the cart test ROM: build/cart_test.gb (needs RGBDS: brew install rgbds)
set -e
cd "$(dirname "$0")"
mkdir -p build
rgbasm -o build/cart_test.o cart_test.asm
rgblink -t -p 0xFF -o build/cart_test.gb -n build/cart_test.sym build/cart_test.o
rgbfix -v -p 0xFF -t MGBTEST -m ROM -r 0 build/cart_test.gb
echo "ROM: $(pwd)/build/cart_test.gb"
