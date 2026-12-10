#!/bin/sh
# Build the test ROMs into build/ (needs RGBDS: brew install rgbds)
#   cart_test.gb  bus soak test (checksum of the whole ROM over the cart bus)
#   midi_mon.gb   shows bytes read from the cart MIDI register ($7FF0)
set -e
cd "$(dirname "$0")"
mkdir -p build
for rom in cart_test:MGBTEST midi_mon:MIDIMON; do
    name=${rom%%:*}; title=${rom##*:}
    rgbasm -o build/$name.o $name.asm
    rgblink -t -p 0xFF -o build/$name.gb -n build/$name.sym build/$name.o
    rgbfix -v -p 0xFF -t $title -m ROM -r 0 build/$name.gb
    echo "ROM: $(pwd)/build/$name.gb"
done
