"""Reset the Tab5 through the USB Serial/JTAG port and print its boot log for a few seconds.

    python probes/bootlog.py [SECONDS] [PATTERN]
Lines matching PATTERN (a regular expression, case-insensitive) are printed; all of them
when it's left out.
"""
import re
import sys
import time
import serial

secs = float(sys.argv[1]) if len(sys.argv) > 1 else 8
pat = re.compile(sys.argv[2], re.I) if len(sys.argv) > 2 else None
s = serial.Serial()
s.port, s.baudrate, s.timeout = "COM5", 115200, 0.2
s.dtr = s.rts = False
s.open()
# USB Serial/JTAG reset: RTS pulses the chip's reset
s.rts = True
time.sleep(0.1)
s.rts = False
end = time.time() + secs
buf = b""
while time.time() < end:
    buf += s.read(4096)
for line in buf.decode("utf-8", "replace").splitlines():
    line = re.sub(r"\x1b\[[0-9;]*m", "", line)
    if not pat or pat.search(line):
        print(line)
