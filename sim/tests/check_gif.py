import sys
from PIL import Image
pal = [(i, 255 - i, (i * 7) & 255) for i in range(256)]
im = Image.open(sys.argv[1]); n = 0
while True:
    f = im.convert("RGB"); px = f.load(); w, h = f.size; bad = 0; first = None
    for y in range(h):
        for x in range(w):
            want = ((x * 37 + y * 101 + (x * y) % 13) & 255) if n == 2 else ((x + y * 2 + n * 40) & 255)
            if px[x, y] != pal[want]:
                bad += 1
                if first is None: first = (x, y, px[x, y], pal[want])
    print("frame", n, "mismatched", bad, "first", first)
    n += 1
    try: im.seek(im.tell() + 1)
    except EOFError: break
