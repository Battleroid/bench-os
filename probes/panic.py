"""Send one console command and print everything for a while (to catch a panic's backtrace)."""
import serial, sys, time
s = serial.Serial(); s.port = "COM5"; s.baudrate = 115200; s.timeout = 0.2; s.dtr = s.rts = False; s.open()
time.sleep(0.5); s.read(1 << 20)
s.write((sys.argv[1] + "\r\n").encode())
t, out = time.time(), b""
while time.time() - t < float(sys.argv[2] if len(sys.argv) > 2 else 8): out += s.read(65536)
txt = out.decode("utf-8", "replace")
keep = [l for l in txt.splitlines() if any(k in l for k in ("Guru", "panic", "abort", "Backtrace", "MEPC", "RA ", "assert", "Stack", "PC ", "0x4", "MCAUSE", "MTVAL", "Core", "rst:", "ESP-ROM", "E (", "W ("))]
print("\n".join(keep[:80]) if keep else txt[-3000:])
