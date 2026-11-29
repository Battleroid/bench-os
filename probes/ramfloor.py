"""Internal RAM's low point with the Wi-Fi radio up (the Network panel starts it) and the camera
recording for ~6 s."""
import serial, time
s = serial.Serial(); s.port = "COM5"; s.baudrate = 115200; s.timeout = 0.3; s.dtr = s.rts = False; s.open()
s.read(1 << 20)
def cmd(c, wait=1.5):
    s.write((c + "\r\n").encode()); time.sleep(wait)
    out = s.read(1 << 20).decode("utf-8", "replace")
    print(f"===== {c}\n" + "\n".join(l for l in out.splitlines() if l.startswith(("STATS", "WIFI", "I (", "Guru")) and ("camera" in l or "STATS" in l or "WIFI" in l or "Guru" in l)))
cmd("open panels network", 6)
cmd("wifi", 1)
cmd("stats", 1)
cmd("open camera", 4)
cmd("tap 577 625", 6)      # Record
cmd("tap 577 625", 3)      # Stop
cmd("stats", 1)
cmd("chord w", 2)
cmd("stats", 1)
