"""Sound Recorder and Media Player on the device: record a few seconds, check the WAV, play it.
Taps are in screen pixels for the windows where they open by default (Sound Recorder alone)."""
import serial, subprocess, sys, time
s = serial.Serial(); s.port = "COM5"; s.baudrate = 115200; s.timeout = 0.3; s.dtr = s.rts = False; s.open()
s.read(1 << 20)
def cmd(c, wait=1.5):
    s.write((c + "\r\n").encode()); time.sleep(wait)
    out = s.read(1 << 20).decode("utf-8", "replace")
    lines = [l for l in out.splitlines() if l.strip() and not l.startswith("tab5desk>") and l.strip() != c and len(l) < 300]
    print(f"===== {c}\n" + "\n".join(lines))
cmd("tap 740 469", 4)            # Record
cmd("stats", 1)
s.close()
subprocess.run([sys.executable, "tools/shot.py", sys.argv[1] if len(sys.argv) > 1 else "rec.png"])
s.open()
cmd("tap 580 469", 2)            # Stop
cmd("ls /sd/Recordings", 1.5)
cmd("tap 445 469", 3)            # Play: opens the Media Player on it
cmd("stats", 1)
