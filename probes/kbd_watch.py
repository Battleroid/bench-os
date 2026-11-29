"""Collect keyboard-probe lines from COM5 for N seconds (default 90) into a log, echoing them."""
import serial, sys, time
secs = float(sys.argv[1]) if len(sys.argv) > 1 else 90
out = open(sys.argv[2] if len(sys.argv) > 2 else "kbd.log", "w")
s = serial.Serial(); s.port = "COM5"; s.baudrate = 115200; s.timeout = 0.2; s.dtr = s.rts = False; s.open()
end = time.time() + secs; buf = b""
while time.time() < end:
    buf += s.read(4096)
    while b"\n" in buf:
        l, buf = buf.split(b"\n", 1); l = l.decode("utf-8", "replace").strip()
        if l: out.write(l + "\n"); out.flush(); print(l, flush=True)
