"""Send console commands to a running tab5os over COM5 and print the replies."""
import serial, sys, time
s = serial.Serial(); s.port = "COM5"; s.baudrate = 115200; s.timeout = 0.3; s.dtr = s.rts = False; s.open()
s.read(65536)
for cmd in sys.argv[1:]:
    s.write((cmd + "\r\n").encode()); time.sleep(float(__import__("os").environ.get("T5WAIT","1.2")))
    out = s.read(65536).decode("utf-8", "replace")
    print(f"===== {cmd}\n{out.strip()}")
