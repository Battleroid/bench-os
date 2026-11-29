"""Keep one core busy for about 8 s from Lua (sleeping briefly so the time budget never trips),
then print what the console said."""
import serial, time
s = serial.Serial(); s.port = "COM5"; s.baudrate = 115200; s.timeout = 0.3; s.dtr = s.rts = False; s.open()
s.read(1 << 20)
s.write(b'lua "for i = 1, 80 do local t = app.ms(); while app.ms() - t < 95 do end; sleep(5) end; print(\'load done\')"\r\n')
time.sleep(2.5)
print(s.read(1 << 16).decode("utf-8", "replace")[-600:])
