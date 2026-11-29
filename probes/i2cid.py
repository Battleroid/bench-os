"""Identify the backpack's I2C devices: chip-ID registers of the likely parts, and a raw look at unknowns."""
import serial, time
s = serial.Serial(); s.port = "COM5"; s.baudrate = 115200; s.timeout = 0.3; s.dtr = s.rts = False; s.open()
s.read(1 << 20)
H = "local function hx(s) if not s then return 'nack' end local t = {} for i = 1, #s do t[#t+1] = string.format('%02X', s:byte(i)) end return table.concat(t, ' ') end "
LUA = [
    # unknown at 0x73: a plain read (no register), and a write of nothing
    "print('0x73 raw', hx(i2c.read(0x73, nil, 4))); print('0x73 w0', i2c.write(0x73))",
    # MLX90640: device ID words at 0x2407 (16-bit register address)
    "print('0x33 w', i2c.write(0x33, 0x24, 0x07)); print('0x33 id', hx(i2c.read(0x33, nil, 6)))",
    # SCD30: firmware version, command 0xD100
    "print('0x61 w', i2c.write(0x61, 0xD1, 0x00)); sleep(5); print('0x61 fw', hx(i2c.read(0x61, nil, 3)))",
]
for code in LUA:
    s.write(('lua -p i2c "' + H + code + '"\r\n').encode()); time.sleep(2.5)
    out = s.read(1 << 20).decode("utf-8", "replace")
    print("\n".join(l for l in out.splitlines() if l.startswith("LUA") or "error" in l.lower()))
