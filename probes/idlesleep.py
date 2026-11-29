"""The idle timer: with sleep_min 1, the display should sleep after a minute untouched, and a tap wake it."""
import serial, time
s = serial.Serial(); s.port = "COM5"; s.baudrate = 115200; s.timeout = 0.3; s.dtr = s.rts = False; s.open()
s.read(1 << 20)
def cmd(c, wait=1.2):
    s.write((c + "\r\n").encode()); time.sleep(wait)
    out = s.read(1 << 20).decode("utf-8", "replace")
    got = [l for l in out.splitlines() if l.startswith(("STATS", "SET", "TAP"))]
    print(f"{c:24s} " + " | ".join(x.split("kbd=1 ")[-1] if x.startswith("STATS") else x for x in got))
cmd("set sleep_min 1")
cmd("tap 1100 500")          # touch once (empty desktop), so the minute starts now
cmd("stats")
time.sleep(50)
cmd("stats")                 # ~52 s: still awake
time.sleep(15)
cmd("stats")                 # ~68 s: asleep
cmd("tap 1100 500")
cmd("stats")                 # awake again
cmd("set sleep_min 5")
