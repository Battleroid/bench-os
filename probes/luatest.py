"""Device checks for the Lua runtime over the serial console ('lua' command).

    python probes/luatest.py
Each case runs as a throwaway app; the lines it prints and how it ended are shown.
"""
import sys
import time
import serial

CASES = [
    ("I2C: BMP390 chip id", 'lua -p i2c "local s = i2c.read(0x77, 0, 1); print(s and string.format(\'0x%02X\', s:byte()) or \'no answer\')"', 3),
    ("I2C: scan while the sensor task runs", 'lua -p i2c "local t = i2c.scan(); local o = {}; for _, a in ipairs(t) do o[#o+1] = string.format(\'0x%02X\', a) end; print(table.concat(o, \' \'))"', 6),
    ("sensors still live after the scan", 'lua -p sensors "local v, age = sensors.read(\'bmp390.press\'); print(v, age)"', 3),
    ("GPIO: input on G16", 'lua -p gpio "gpio.mode(16, \'pullup\'); print(gpio.read(16))"', 3),
    ("GPIO: a pin apps can't use", 'lua -p gpio "gpio.mode(3, \'out\')"', 3),
    ("GPIO without the permission", 'lua -p none "gpio.write(16, 1)"', 3),
    ("fs: inside its own folder", 'lua -p none "fs.write(\'note.txt\', \'hi\'); print(fs.read(\'note.txt\'))"', 3),
    ("fs: outside its folder, no permission", 'lua -p none "print(fs.read(\'/data/apps/hello/main.lua\'))"', 3),
    ("fs: a look-alike folder name", 'lua -p none "print(fs.read(\'/data/apps/serial-other/x\'))"', 3),
    ("load refuses bytecode", 'lua -p none "print(load(string.dump(function() end)))"', 3),
    ("memory cap (256 KB)", 'lua -p none -m 256 "local t = {}; for i = 1, 1e7 do t[i] = string.rep(\'x\', 100) .. i end"', 8),
    ("3 second budget in an app", 'lua -p none "while true do end"', 7),
    ("deep recursion", 'lua -p none "local function f(n) if n == 0 then return 0 end return 1 + f(n - 1) end print(f(150000))"', 6),
    ("a nested expression", 'lua -p none "print(((((((((((((((((((((1)))))))))))))))))))))"', 3),
]

s = serial.Serial()
s.port, s.baudrate, s.timeout = "COM5", 115200, 0.2
s.dtr = s.rts = False
s.open()
for title, cmd, wait in CASES:
    s.reset_input_buffer()
    s.write((cmd + "\r\n").encode())
    end = time.time() + wait
    out = b""
    while time.time() < end:
        out += s.read(4096)
        if b"LUA END" in out and b"bytes of its stack" in out:
            break
    lines = [l for l in out.decode("utf-8", "replace").splitlines()
             if l.startswith(("LUA", "thread", "[serial]")) and not l.startswith("lua ")]
    print(f"== {title}")
    for l in lines:
        if not l.startswith("[serial]"):
            print("   " + l[:200])
    sys.stdout.flush()
