"""Grab a tab5os screenshot ('shot 2' = half size) over the console and save it as PNG."""
import base64, re, serial, struct, sys, time, zlib
out = sys.argv[1] if len(sys.argv) > 1 else "t5os.png"
s = serial.Serial(); s.port = "COM5"; s.baudrate = 115200; s.timeout = 0.5; s.dtr = s.rts = False; s.open()
s.read(65536); s.write(b"shot 2\r\n")
buf = b""; end = time.time() + 90; quiet = 0
while time.time() < end:
    d = s.read(65536)
    if d: buf += d; quiet = 0
    elif b"SHOT " in buf:
        quiet += 1
        if quiet > 6: break
txt = buf.decode("ascii", "replace")
m = re.search(r"SHOT (\d+) (\d+)", txt); w, h = int(m.group(1)), int(m.group(2))
b64 = "".join(l.strip() for l in txt[m.end():].splitlines() if re.fullmatch(r"[A-Za-z0-9+/=]{8,}", l.strip()))
raw = base64.b64decode(b64 + "=" * (-len(b64) % 4))
print("pixels", len(raw) // 2, "expected", w * h)
rgb = bytearray()
for i in range(0, min(len(raw), w * h * 2), 2):
    v = raw[i] | raw[i + 1] << 8
    rgb += bytes(((v >> 11 & 31) * 255 // 31, (v >> 5 & 63) * 255 // 63, (v & 31) * 255 // 31))
rgb += bytes(w * h * 3 - len(rgb))
rows = b"".join(b"\0" + bytes(rgb[y * w * 3:(y + 1) * w * 3]) for y in range(h))
ch = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
open(out, "wb").write(b"\x89PNG\r\n\x1a\n" + ch(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + ch(b"IDAT", zlib.compress(rows)) + ch(b"IEND", b""))
print("saved", out, w, h)
