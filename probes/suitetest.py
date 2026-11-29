"""Open every app of the suite on the device in turn; watch for panics and errors, report memory."""
import re, serial, sys, time
s = serial.Serial(); s.port = "COM5"; s.baudrate = 115200; s.timeout = 0.3; s.dtr = s.rts = False; s.open()
s.read(1 << 20)
def cmd(c, wait=1.5):
    s.write((c + "\r\n").encode()); time.sleep(wait)
    out = s.read(1 << 20).decode("utf-8", "replace")
    bad = [l for l in out.splitlines() if re.search(r"Guru|panic|abort\(|E \(\d+\) (?!temperature)", l)]
    st = re.search(r"int_free=(\d+) int_min=(\d+) psram_free=(\d+)", out)
    print(f"{c:52s} {'OPEN ok' if 'ok' in out and 'OPEN' in out else ''} {' | '.join(bad)[:200]}"
          + (f" int {int(st.group(1))//1024}K min {int(st.group(2))//1024}K psram {int(st.group(3))//1048576}M" if st else ""))
    if any("Guru" in b for b in bad): sys.exit("PANIC")
    return out
for app in ["calc", "sticky", "clock", "calendar", "puzzle", "keyview", "find", "graph", "launcher"]:
    cmd(f"open {app}", 1.5)
cmd('open picture "/sd/DCIM/Picture 2026-11-29 041817.jpg"', 4)
cmd("stats", 1)
