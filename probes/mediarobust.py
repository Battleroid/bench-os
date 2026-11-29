"""Media edge cases on the device: a 2.9 MB MP3 (open time and UI stall), the newest camera clip with a
seek and a close mid-play, then the MP3 again. Watches for panics and for PSRAM coming back."""
import re, serial, time
s = serial.Serial(); s.port = "COM5"; s.baudrate = 115200; s.timeout = 0.3; s.dtr = s.rts = False; s.open()
s.read(1 << 20)
def cmd(c, wait=1.5):
    s.write((c + "\r\n").encode()); time.sleep(wait)
    out = s.read(1 << 20).decode("utf-8", "replace")
    keep = [l for l in out.splitlines() if re.match(r"(STATS|LUA|LS|\s+\d+ |Guru|E \(|W \(\d+\) t5|.*panic|OPEN)", l)]
    print(f"===== {c}\n" + "\n".join(keep[-10:]))
    if "Guru" in out: raise SystemExit("PANIC")
    return out
def psram(out):
    m = re.search(r"psram_free=(\d+)", out); return int(m.group(1)) if m else -1
cmd('lua -p all -m 8192 "local d = fs.read(\'/sd/Music/two-tones.mp3\'); fs.write(\'/sd/Music/big.mp3\', string.rep(d, 40)); print(#d * 40)"', 8)
base = psram(cmd("stats", 1))
avis = re.findall(r"(Movie [0-9-]+ \d+\.avi)", cmd("ls /sd/DCIM", 2))
clip = sorted(avis)[-1]
t = time.time(); cmd(f'open player "/sd/DCIM/{clip}"', 3); print(f"  (opened {clip})")
cmd("stats", 1)
cmd("tap 600 461", 2)            # seek about three quarters in
cmd("stats", 1)
cmd("chord w", 2)                # close the player mid-play
after = psram(cmd("stats", 1))
print(f"  PSRAM before {base}, after closing the movie {after}")
t = time.time(); s.write(b'open player /sd/Music/big.mp3\r\n')
out = b""
while b"OPEN player" not in out and time.time() - t < 30: out += s.read(4096)
print(f"  big MP3 open took {time.time() - t:.1f} s")
time.sleep(3)
cmd("stats", 1)
cmd("tap 600 461", 2)            # seek in the MP3
cmd("stats", 1)
cmd("chord w", 2)
cmd("stats", 1)
