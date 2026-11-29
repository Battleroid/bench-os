"""Grab the Tab5's current screen over USB serial and save it as a PNG.

    py -3.10 tools/screenshot.py [out.png] [--port COM5]

Sends 'S' to the bring-up firmware, which answers "SHOT <w> <h>" and the raw RGB565 frame.
Shows what the firmware drew, not rotation or backlight: look at the device for those.
"""
import argparse
import struct
import sys
import time
import zlib

import serial


def write_png(path, w, h, rgb):
    def chunk(tag, data):
        c = tag + data
        return struct.pack(">I", len(data)) + c + struct.pack(">I", zlib.crc32(c) & 0xFFFFFFFF)
    rows = b"".join(b"\x00" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out", nargs="?", default="screenshot.png")
    ap.add_argument("--port", default="COM5")
    a = ap.parse_args()

    s = serial.Serial()
    s.port, s.baudrate, s.timeout = a.port, 115200, 2
    s.dtr = s.rts = False
    s.open()
    s.reset_input_buffer()
    s.write(b"S")
    deadline = time.time() + 10
    while True:
        line = s.readline().decode("utf-8", "replace").strip()
        if line.startswith("SHOT "):
            break
        if time.time() > deadline:
            sys.exit("no SHOT header (is the bring-up firmware running?)")
    if line == "SHOT FAIL":
        sys.exit("firmware has no frame buffer")
    _, w, h = line.split()
    w, h = int(w), int(h)
    need = w * h * 2
    data = bytearray()
    end = time.time() + 60
    while len(data) < need and time.time() < end:
        data += s.read(need - len(data))
    s.close()
    if len(data) < need:
        sys.exit(f"short frame: {len(data)} of {need} bytes")

    rgb = bytearray(w * h * 3)
    for i in range(w * h):
        v = (data[2 * i] << 8) | data[2 * i + 1]          # big-endian RGB565
        r, g, b = (v >> 11) & 31, (v >> 5) & 63, v & 31
        rgb[3 * i:3 * i + 3] = bytes(((r * 527 + 23) >> 6, (g * 259 + 33) >> 6, (b * 527 + 23) >> 6))
    write_png(a.out, w, h, bytes(rgb))
    print(f"saved {a.out} ({w}x{h})")


if __name__ == "__main__":
    main()
