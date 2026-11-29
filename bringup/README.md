# Tab5 backpack bring-up firmware

Tests the **compact sensor backpack** (`Desktop/tab5-sensor-backpack/compact/`) on an M5Stack Tab5, using an Adafruit BMP390 (0x77) as the test sensor. It is also the starting point for the full custom firmware.

What it checks, in order: Tab5 switches 5 V onto the M5-Bus (`EXT5V_EN`, IO expander 0x43 pin 2) → the backpack's LDO powers the STEMMA QT ports → the G3 (SDA) / G4 (SCL) bus has pull-ups → a device answers at 0x77 → its chip ID is 0x60 (BMP390) → readings are live.

## Screen

- Status banner: green **BMP390 FOUND @ 0x77** with the chip ID, amber while searching, red **NOT FOUND** or **SENSOR LOST** with the reason (unpowered bus, nothing answering, wrong chip ID).
- Temperature (°C), pressure (hPa, and Pa), altitude (m, against 1013.25 hPa), with min/max and pressure span.
- Diagnostics: devices on the backpack bus and on the Tab5 internal bus, SDA/SCL idle levels, read and error counts.

With no sensor found it rescans every 2 s, so you can plug one in while it runs. Three failed reads in a row mark the sensor lost and it goes back to searching.

## Build and flash

PlatformIO lives in `%USERPROFILE%\.platformio\penv` (Python 3.10 venv).

```powershell
$env:PYTHONIOENCODING = "utf-8"; & "$env:USERPROFILE\.platformio\penv\Scripts\pio.exe" run -t upload --upload-port COM5
```

The Tab5 shows up as COM5 and enters download mode by itself; no button needed.

## Test from the PC

```powershell
py -3.10 tools/monitor.py
```

Resets the Tab5, listens for 15 s and prints PASS/FAIL for each check. Options: `--no-reset`, `--watch` (just print the serial lines), `--expect-absent` (run with the sensor unplugged; passes if the firmware reports it missing), `--port`, `--seconds`.

```powershell
py -3.10 tools/screenshot.py screenshot.png
```

Saves what the firmware drew as a PNG (sends `S` over serial). It doesn't show rotation or backlight, so check those on the device.

The firmware prints one line per event (`SCAN EXT 0x77`, `BMP FOUND addr=0x77 id=0x60 name=BMP390`, `BMP T=27.87 P=101924.0 ALT=-49.7 n=1 err=0`) and repeats its full status every 5 s, so a listener that connects late still sees everything.

## Results, 2026-11-28

Run on this Tab5 (ESP32-P4 rev v1.3, 16 MB flash, M5Unified detects it as the original Tab5) with the compact board at its factory jumper settings and a BMP390 on one port. `tools/monitor.py`: **PASS**, all 13 checks. The screenshot matches the serial readings.

- Hot-plug: unplugged, the sensor was reported lost (after 3 failed reads) and then not found ("no device answers"). Plugged back in, it was found again with no reboot and readings carried on.
- Power control: with the M5-Bus 5 V switched off, SDA/SCL read low (board unpowered). With it on, they read high.
- Backpack bus G3/G4: `0x77`, chip ID 0x60 (BMP390). SDA/SCL idle high, so the LDO and the 4.7k pull-ups are working.
- Readings: 27.8 °C, 1019.25 hPa, 0 errors over about 25 reads at 2 Hz.
- Tab5 internal bus (control): `0x10 0x28 0x32 0x36 0x40 0x41 0x43 0x44 0x55 0x68`.
- DESIGN.md open item 1 is settled: M5Unified puts the internal bus on I2C controller 1 and only reserves controller 0 for Port A, without starting it unless an external RTC or IMU is configured. Arduino `Wire` on controller 0, pins 3/4, works alongside it.

Not yet checked:
- Running on battery with no USB host attached.
- Altitude reads about −49 m only because sea level is assumed to be 1013.25 hPa. It isn't calibrated.

## Restoring the original firmware

A full 16 MB image of the Tab5's flash from before the first flash is in `../backups/tab5-factory-2026-11-28.bin` (SHA-256 `e4ef880a…32c9cb5`; git-ignored).

```powershell
& "$env:USERPROFILE\.platformio\penv\Scripts\esptool.exe" --port COM5 -b 1500000 write-flash 0 ../backups/tab5-factory-2026-11-28.bin
```

## Toolchain notes (Windows)

- `click` must be below 8.2 or the bundled esptool fails at import (`pip install "click<8.2"` in the penv). This is a `click` problem, not a Python 3.14 one.
- Set `PYTHONIOENCODING=utf-8` for uploads. Without it esptool crashes printing its progress bar to a cp1252 pipe and the upload hangs.
- pioarduino puts the RISC-V compiler in `~/.platformio/tools/toolchain-riscv32-esp`, but the build looks in `~/.platformio/packages/toolchain-riscv32-esp`. The contents were copied across once; do it again if the build says `riscv32-esp-elf-g++ is not recognized`.
- Screen rotation is 3. Rotation 1 is upside down the way the Tab5 sits in the keyboard.
- The `No such option: --ng` box in the upload log is harmless. The flash is verified.
