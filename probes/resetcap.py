"""Reset the Tab5 (RTS pulse, like esptool's hard reset) and capture serial for N seconds."""
import serial, sys, time
secs = float(sys.argv[1]) if len(sys.argv) > 1 else 10
s = serial.Serial(); s.port = "COM5"; s.baudrate = 115200; s.timeout = 0.1; s.dtr = s.rts = False; s.open()
s.rts = True; time.sleep(0.1); s.rts = False; s.close()
t0 = time.time(); buf = b""
while time.time() - t0 < secs:
    try:
        s.open(); break
    except serial.SerialException:
        time.sleep(0.05)
while time.time() - t0 < secs:
    try: buf += s.read(4096)
    except serial.SerialException: time.sleep(0.05)
sys.stdout.buffer.write(buf)
