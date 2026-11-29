"""UART checks for Bench OS's Lua uart module, over the console on COM5.

    python probes/uarttest.py [--boot]

--boot waits for a fresh boot first (run it right after flashing) so the log shows which open, if
any, warns about a pin already in use. Nothing is wired to the ports, so reads return nil: this
checks open, close, exclusivity and permissions, not data on the wire (jumper G37 to G38 for that).
"""
import serial, sys, time
CMDS = [
    ('lua -p uart "local p = uart.open(\'mbus\', 115200); p:close(); print(\'first open ok\')"', 3),
    ('lua -p uart "local p = uart.open(\'mbus\', 115200); p:close(); print(\'second open ok\')"', 3),
    ('lua -p uart "local p = uart.open(\'mbus\', 115200); p:write(\'hi\'); print(\'read\', p:read(10, 50)); '
     'print(pcall(uart.open, \'mbus\', 9600)); p:close()"', 3),
    ('lua -p uart "local p = uart.open(\'rs485\', 115200); p:write(\'x\'); print(\'rs485 read\', p:read(4, 30)); p:close()"', 3),
    ('lua -p uart "local p = uart.open(\'mbus\', 115200)"', 3),            # left open: closed when the app ends
    ('lua -p uart "local p = uart.open(\'mbus\', 115200); print(\'reopen after leak ok\'); p:close()"', 3),
    ('lua -p none "print(pcall(uart.open, \'mbus\', 9600))"', 3),
    ('lua -p uart "print(pcall(uart.open, \'nope\', 9600))"', 3),
]
s = serial.Serial(); s.port = "COM5"; s.baudrate = 115200; s.timeout = 0.3; s.dtr = s.rts = False; s.open()
if "--boot" in sys.argv:
    t = time.time(); buf = b""
    while time.time() - t < 20 and b"tab5desk>" not in buf: buf += s.read(4096)
    time.sleep(3)
s.read(1 << 20)
for cmd, wait in CMDS:
    s.write((cmd + "\r\n").encode()); time.sleep(wait)
    out = s.read(1 << 20).decode("utf-8", "replace")
    lines = [l for l in out.splitlines() if l.strip() and not l.startswith("tab5desk>") and l.strip() != cmd and len(l) < 300]
    print(f"===== {cmd}\n" + "\n".join(lines))
