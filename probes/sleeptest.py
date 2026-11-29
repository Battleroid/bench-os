"""Special menu > Sleep on the device, check the backlight is off, tap to wake, check it's back."""
import serial, time
s = serial.Serial(); s.port = "COM5"; s.baudrate = 115200; s.timeout = 0.3; s.dtr = s.rts = False; s.open()
s.read(1 << 20)
def cmd(c, wait=1.2):
    s.write((c + "\r\n").encode()); time.sleep(wait)
    out = s.read(1 << 20).decode("utf-8", "replace")
    print(f"===== {c}\n" + "\n".join(l for l in out.splitlines() if l.startswith(("STATS", "TAP", "E (", "W (t5"))))
cmd("stats")
cmd("tap 365 18", 0.8)      # Special
cmd("tap 400 125", 1.5)     # Sleep
cmd("stats")
cmd("tap 640 400", 1.0)     # wakes, and does nothing else
cmd("stats")
