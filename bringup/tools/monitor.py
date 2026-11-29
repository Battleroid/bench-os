"""Host-side check for the Tab5 backpack bring-up firmware.

Reads the Tab5's USB serial lines and checks the backpack + BMP390 chain.

    py -3.10 tools/monitor.py                 # reset the Tab5, collect 15 s, PASS/FAIL
    py -3.10 tools/monitor.py --no-reset      # don't reset; only checks live readings
    py -3.10 tools/monitor.py --watch         # just print lines until Ctrl+C
    py -3.10 tools/monitor.py --expect-absent # negative test: sensor unplugged

Needs pyserial (`py -3.10 -m pip install pyserial`).
"""
import argparse
import re
import sys
import time

import serial

BMP_RE = re.compile(r"BMP T=(-?[\d.]+) P=([\d.]+) ALT=(-?[\d.]+) n=(\d+) err=(\d+)")


def open_port(port, reset):
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = port, 115200, 0.2
    s.dtr = False
    s.rts = False          # opening must not reset the chip
    s.open()
    if reset:              # USB-Serial/JTAG: pulse RTS = chip reset (as esptool's hard reset)
        s.rts = True
        time.sleep(0.1)
        s.rts = False
        s.close()
        time.sleep(1.5)    # USB re-enumerates after reset
        for _ in range(50):
            try:
                s.open()
                break
            except serial.SerialException:
                time.sleep(0.2)
    return s


def collect(s, seconds, echo=True):
    lines, buf, end = [], b"", time.time() + seconds
    while time.time() < end:
        try:
            buf += s.read(4096)
        except serial.SerialException:
            time.sleep(0.2)
            continue
        while b"\n" in buf:
            raw, buf = buf.split(b"\n", 1)
            line = raw.decode("utf-8", "replace").strip()
            if line:
                lines.append(line)
                if echo:
                    print("  |", line)
    return lines


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="COM5")
    ap.add_argument("--seconds", type=float, default=15)
    ap.add_argument("--no-reset", action="store_true")
    ap.add_argument("--watch", action="store_true")
    ap.add_argument("--expect-absent", action="store_true")
    a = ap.parse_args()

    s = open_port(a.port, reset=not (a.no_reset or a.watch))
    if a.watch:
        try:
            collect(s, 1e9)
        except KeyboardInterrupt:
            pass
        return 0
    lines = collect(s, a.seconds)
    s.close()

    checks = []

    def check(name, ok, detail=""):
        checks.append(ok)
        print(f"{'PASS' if ok else 'FAIL'}  {name}{('  (' + detail + ')') if detail else ''}")

    def first(prefix):
        return next((l for l in lines if l.startswith(prefix)), None)

    if not a.no_reset:
        boot = first("BOOT ")
        check("firmware booted", boot is not None, boot or "no BOOT line")
        after = first("LINES after")
        before = first("LINES before")
        check("backpack unpowered with 5V off (SDA/SCL low)", before == "LINES before SDA=0 SCL=0", before or "missing")
        check("backpack powered (SDA/SCL pulled high after 5V on)", after == "LINES after SDA=1 SCL=1", after or "missing")
        disp = first("DISPLAY")
        check("frame buffer allocated", bool(disp) and disp.startswith("DISPLAY ok"), disp or "missing")
        scan_int = first("SCAN INT")
        check("Tab5 internal bus answers (control)", bool(scan_int) and "none" not in scan_int, scan_int or "missing")

    scan_ext = [l for l in lines if l.startswith("SCAN EXT")]
    readings = [tuple(float(x) for x in m.groups()) for m in map(BMP_RE.match, lines) if m]

    if a.expect_absent:
        nf = first("BMP NOTFOUND")
        check("firmware reports sensor absent", nf is not None and not readings, nf or "got readings")
    else:
        found = first("BMP FOUND")
        if not a.no_reset:
            check("0x77 seen on backpack bus", any("0x77" in l for l in scan_ext), scan_ext[-1] if scan_ext else "no scan line")
            check("BMP390 identified by chip id 0x60", bool(found) and "id=0x60" in found, found or first("BMP NOTFOUND") or "missing")
        check("at least 10 readings", len(readings) >= 10, f"{len(readings)} readings")
        if readings:
            t = [r[0] for r in readings]
            p = [r[1] for r in readings]
            check("temperature plausible (-20..60 C)", all(-20 <= v <= 60 for v in t), f"{min(t):.2f}..{max(t):.2f} C")
            check("pressure plausible (300..1100 hPa)", all(30000 <= v <= 110000 for v in p), f"{min(p)/100:.2f}..{max(p)/100:.2f} hPa")
            check("values are live (pressure changes)", len(set(p)) > 1, f"{len(set(p))} distinct values")
            check("no read errors", readings[-1][4] == 0, f"err={int(readings[-1][4])}")
        check("sensor never lost", "BMP LOST" not in lines)

    ok = all(checks)
    print("\nRESULT:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
