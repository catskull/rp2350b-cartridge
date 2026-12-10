#!/usr/bin/env python3
"""Stream an audio file to the mGB cart's VIN output (bring-up firmware console command 'p').

  python3 firmware/tools/play_audio.py song.mp3 [--boost 9] [--port /dev/cu.usbmodemXXXX]

Decodes anything macOS's afconvert reads (mp3, wav, aiff, m4a, ...) to mono 16-bit at the cart's sample rate
(1 / 31 us = 32258 Hz), normalises it, makes it louder with a soft limiter (--boost dB of gain into a tanh
curve, so peaks round off instead of clipping), converts to unsigned 8-bit with TPDF dither, and sends it
over the console's USB serial port. USB flow control paces the transfer to the playback rate.

On the Game Boy side, VIN is only heard with the "mGB + VIN" ROM (NR50 = FF) and JP1 closed.
"""
import argparse
import array
import glob
import math
import os
import random
import select
import struct
import subprocess
import sys
import tempfile
import termios
import threading
import time
import wave

RATE = 32258                            # firmware SAMPLE_US = 31


def open_raw(path):
    fd = os.open(path, os.O_RDWR | os.O_NOCTTY)
    a = termios.tcgetattr(fd)
    a[0] = a[1] = 0
    a[3] &= ~(termios.ICANON | termios.ECHO | termios.ISIG | termios.IEXTEN)
    a[4] = a[5] = termios.B115200
    termios.tcsetattr(fd, termios.TCSANOW, a)
    return fd


def read_for(fd, seconds):
    out, end = b"", time.time() + seconds
    while time.time() < end:
        if select.select([fd], [], [], 0.05)[0]:
            out += os.read(fd, 4096)
    return out


def find_port():
    for p in sorted(glob.glob("/dev/cu.usbmodem*")):
        try:
            fd = open_raw(p)
        except OSError:
            continue
        read_for(fd, 0.1)
        os.write(fd, b"s")
        found = b"mGB bring-up" in read_for(fd, 0.6)
        os.close(fd)
        if found:
            return p
    sys.exit("no mGB cart console found; pass --port")


def decode(path, boost_db):
    with tempfile.TemporaryDirectory() as tmp:
        wav = os.path.join(tmp, "a.wav")
        subprocess.run(["afconvert", "-f", "WAVE", "-d", f"LEI16@{RATE}", "-c", "1", path, wav], check=True)
        with wave.open(wav) as w:
            pcm = array.array("h", w.readframes(w.getnframes()))
    if sys.byteorder != "little":
        pcm.byteswap()
    peak = max(1, max(abs(v) for v in pcm))
    g = 10 ** (boost_db / 20)
    norm = g / peak                          # peak -> g, then tanh limits to +-1
    full = 126.0 / math.tanh(g)              # so the peak still lands at full scale
    tanh, rnd = (math.tanh if boost_db > 0 else (lambda x: x)), random.random
    if boost_db <= 0:
        norm, full = 1.0 / peak, 126.0
    out = bytearray(len(pcm))
    for i, v in enumerate(pcm):
        u = int(tanh(v * norm) * full + 128.0 + rnd() - rnd() + 0.5)   # TPDF dither, then round
        out[i] = 0 if u < 0 else 255 if u > 255 else u
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("file")
    ap.add_argument("--port")
    ap.add_argument("--boost", type=float, default=9.0,
                    help="loudness boost in dB through a soft limiter (default 9; 0 = plain peak normalising)")
    args = ap.parse_args()

    print(f"decoding {args.file} ...")
    data = decode(args.file, args.boost)
    print(f"{len(data)} samples, {len(data) / RATE:.1f} s at {RATE} Hz")
    port = args.port or find_port()
    fd = open_raw(port)
    read_for(fd, 0.1)

    stop = threading.Event()

    def reader():                           # keep the console drained so the firmware never blocks on printf
        while not stop.is_set():
            if select.select([fd], [], [], 0.1)[0]:
                for line in os.read(fd, 4096).decode(errors="replace").splitlines():
                    if line.startswith("audio:"):
                        print(f"  cart: {line}")

    rt = threading.Thread(target=reader, daemon=True)
    rt.start()
    os.write(fd, b"p" + struct.pack("<I", len(data)))
    t0 = time.time()
    try:
        for i in range(0, len(data), 4096):
            os.write(fd, data[i:i + 4096])
            sent = i + 4096
            if sent % (RATE * 5) < 4096:
                print(f"  {min(sent, len(data)) / RATE:5.1f} s sent", flush=True)
    except KeyboardInterrupt:
        print("stopped (the cart times out after 1 s)")
    time.sleep(1.0 + 16384 / RATE)          # let the cart drain its buffer and report
    stop.set()
    rt.join()
    os.close(fd)
    print(f"took {time.time() - t0:.1f} s")


if __name__ == "__main__":
    main()
