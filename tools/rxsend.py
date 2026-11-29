"""Send a file to the Tab5 over the USB console, in binary (the 'rx' console command).

    python tools/rxsend.py LOCAL /sd/PATH [--port COM5]

Blocks of 8 KB, each followed by its CRC-32; the device answers RXOK (next block) or RXBAD
(that block again). Much faster than probes/putfile.py, which sends base64 lines.
"""
import argparse, os, sys, time, zlib
import serial

BLK = 8192
ap = argparse.ArgumentParser()
ap.add_argument("local")
ap.add_argument("remote")
ap.add_argument("--port", default="COM5")
a = ap.parse_args()
data = open(a.local, "rb").read()
s = serial.Serial(); s.port, s.baudrate, s.timeout = a.port, 115200, 5; s.dtr = s.rts = False; s.open()
s.reset_input_buffer()
s.write(f'rx "{a.remote}" {len(data)}\r\n'.encode())

def line(want):
    buf = b""
    t = time.time()
    while time.time() - t < 10:
        buf += s.read(1)
        if buf.endswith(b"\n"):
            l = buf.decode("ascii", "replace").strip()
            buf = b""
            if any(l.startswith(w) for w in want):
                return l
    sys.exit("no answer from the device")

r = line(("RXREADY", "RXFAIL"))
if r.startswith("RXFAIL"): sys.exit(r)
t0 = time.time()
blk = 0
nblk = (len(data) + BLK - 1) // BLK
while blk < nblk or (blk == 0 and not data):
    chunk = data[blk * BLK:(blk + 1) * BLK]
    s.write(chunk + zlib.crc32(chunk).to_bytes(4, "little"))
    r = line(("RXOK", "RXBAD", "RXFAIL", "RXDONE"))
    if r.startswith("RXOK"):
        blk = int(r.split()[1])
        if blk % 128 == 0 or blk == nblk:
            done = min(len(data), blk * BLK)
            print(f"  {done >> 20} of {len(data) >> 20} MB, {done / max(0.001, time.time() - t0) / 1024:.0f} KB/s", flush=True)
    elif r.startswith("RXBAD"):
        blk = int(r.split()[1])
        print(f"  block {blk} again", flush=True)
    else:
        sys.exit(r)
    if blk >= nblk: break
print(line(("RXDONE", "RXFAIL")), f"in {time.time() - t0:.0f} s")
