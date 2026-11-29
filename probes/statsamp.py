"""Sample the 'stats' console command once a second for N seconds."""
import re, serial, sys, time
n = int(sys.argv[1]) if len(sys.argv) > 1 else 20
s = serial.Serial(); s.port = "COM5"; s.baudrate = 115200; s.timeout = 0.2; s.dtr = s.rts = False; s.open(); s.read(65536)
for i in range(n):
    s.write(b"stats\r\n"); time.sleep(1.0)
    m = re.search(rb"STATS [^\r\n]+", s.read(65536))
    print(f"{i:2d}s", m.group(0).decode() if m else "-", flush=True)
