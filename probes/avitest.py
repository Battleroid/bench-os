"""Record ~5 s of video with the Camera app (window at its default place), then list DCIM and play the
newest AVI in the Media Player."""
import re, serial, time
s = serial.Serial(); s.port = "COM5"; s.baudrate = 115200; s.timeout = 0.3; s.dtr = s.rts = False; s.open()
s.read(1 << 20)
def cmd(c, wait=1.5, show=True):
    s.write((c + "\r\n").encode()); time.sleep(wait)
    out = s.read(1 << 20).decode("utf-8", "replace")
    if show:
        lines = [l for l in out.splitlines() if l.strip() and not l.startswith("tab5desk>") and l.strip() != c and len(l) < 300]
        print(f"===== {c}\n" + "\n".join(lines[-12:]))
    return out
cmd("tap 577 625", 6)      # Record
cmd("tap 577 625", 3)      # Stop
cmd("tap 114 73", 2)       # the Camera window's close box
out = cmd("ls /sd/DCIM", 2)
avis = re.findall(r"\s(\d+) (\S+\.avi)", out)
if avis:
    name = sorted(n for _, n in avis)[-1]
    cmd(f"open player /sd/DCIM/{name}", 6)
    cmd("stats", 1)
else:
    print("no AVI recorded")
