"""Makes the simulator's test picture, sim/root/sd/DCIM/Test Landscape.png (1280 x 720: sky,
two hills, a sun). The Picture Viewer scripts (zoom.txt, deskpic.txt, suite.txt) open it.
Plain Python, no imaging library.

    python sim/make_test_media.py"""
import os, struct, zlib

W, H = 1280, 720
here = os.path.dirname(os.path.abspath(__file__))
out = os.path.join(here, "root", "sd", "DCIM", "Test Landscape.png")
os.makedirs(os.path.dirname(out), exist_ok=True)

SKY, HILL, SUN = (0x5b, 0x8f, 0xd0), (0x2b, 0x6e, 0x43), (0xff, 0xdd, 0x55)
hills = [(470, 330, 470), (840, 300, 430)]          # peak x, peak y, half width
rows = bytearray()
for y in range(H):
    rows.append(0)
    for x in range(W):
        c = SKY
        if (x - 930) ** 2 + (y - 160) ** 2 < 70 ** 2:
            c = SUN
        for px, py, hw in hills:
            if y >= py + (H - py) * abs(x - px) / hw:
                c = HILL
        rows += bytes(c)

def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xffffffff)

png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0)) + \
      chunk(b"IDAT", zlib.compress(bytes(rows), 9)) + chunk(b"IEND", b"")
open(out, "wb").write(png)
print(out, len(png), "bytes")
