"""Screenshot of the Tab5 desktop OS over USB serial ('shot' console command) -> PNG.

    py -3.10 tools/shot.py [out.png] [--port COM5]
"""
import argparse, base64, re, struct, sys, time, zlib
import serial

ap = argparse.ArgumentParser()
ap.add_argument("out", nargs="?", default="shot.png")
ap.add_argument("--port", default="COM5")
a = ap.parse_args()
s = serial.Serial(); s.port, s.baudrate, s.timeout = a.port, 115200, 0.5; s.dtr = s.rts = False; s.open()
s.read(65536); s.write(b"shot\r\n")
buf = b""; end = time.time() + 120
while time.time() < end and b"SHOT END" not in buf and b"SHOT FAIL" not in buf:
    buf += s.read(1 << 16)
s.close()
txt = buf.decode("ascii", "replace")
m = re.search(r"SHOT (\d+) (\d+)\r?\n", txt)
if not m: sys.exit("no screenshot: " + txt[-200:])
w, h = int(m.group(1)), int(m.group(2))
body = txt[m.end():txt.index("SHOT END")]
lines = [l.strip() for l in body.splitlines() if re.fullmatch(r"[A-Za-z0-9+/]+={0,2}", l.strip() or "!")]
per_row = -(-w * 2 // 72)
if len(lines) != h * per_row: print(f"warning: {len(lines)} data lines, expected {h * per_row} (log output interleaved?)")
def dec(l):
    try: return base64.b64decode(l)
    except Exception: return bytes(72)          # a line that arrived broken: a black strip
raw = b"".join(dec(l) for l in lines)
if len(raw) < w * h * 2:
    print(f"short: {len(raw)} of {w*h*2} bytes, padded (a few rows will be shifted)")
    raw += bytes(w * h * 2 - len(raw))
rgb = bytearray(w * h * 3)
for i in range(w * h):
    v = raw[2 * i] | raw[2 * i + 1] << 8          # LVGL RGB565, little-endian
    rgb[3*i:3*i+3] = bytes(((v >> 11 & 31) * 255 // 31, (v >> 5 & 63) * 255 // 63, (v & 31) * 255 // 31))
rows = b"".join(b"\0" + bytes(rgb[y*w*3:(y+1)*w*3]) for y in range(h))
ch = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
open(a.out, "wb").write(b"\x89PNG\r\n\x1a\n" + ch(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + ch(b"IDAT", zlib.compress(rows, 6)) + ch(b"IEND", b""))
print("saved", a.out, w, h)
