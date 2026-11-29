"""Copy a small file from the PC to the Tab5 over the console: py probes/putfile.py LOCAL /sd/PATH
Each line carries its offset, so a line the console garbles is just sent again."""
import base64, re, serial, sys, time
src, dst = sys.argv[1], sys.argv[2]
data = open(src, "rb").read()
s = serial.Serial(); s.port = "COM5"; s.baudrate = 115200; s.timeout = 0.05; s.dtr = s.rts = False; s.open()
s.read(1 << 20)
CH = 150                                   # bytes a line: the USB console drops input past ~256 characters
for i in range(0, len(data), CH):
    piece = data[i:i + CH]
    for attempt in range(4):
        s.write(f'putb "{dst}" {i} {base64.b64encode(piece).decode()}\r\n'.encode())
        out, t = b"", time.time()
        while not re.search(rb"PUTB \d+ \d+|PUTB bad|cannot|Unrecognized", out) and time.time() - t < 10: out += s.read(4096)
        m = re.search(rb"PUTB (\d+) (\d+)", out)
        if m and int(m.group(1)) == len(piece) and int(m.group(2)) == i + len(piece): break
        time.sleep(0.2); s.read(1 << 16)
    else:
        sys.exit(f"failed at byte {i}: {out[-160:]!r}")
    if i // CH % 100 == 0: print(f"  {i + len(piece)}/{len(data)}")
print(f"done: {len(data)} bytes to {dst}")
