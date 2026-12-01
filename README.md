# Bench OS

A Mac OS 9–style desktop for the [M5Stack Tab5](https://docs.m5stack.com/en/core/Tab5): a 5-inch ESP32-P4 tablet. Bench OS turns it into a little bench computer:
- Windows you drag, resize, collapse and tuck into tabs, a menu bar, and a control strip.
- Live sensor dashboards and a data logger.
- A thermal camera.
- A Meshtastic radio client with offline topo maps.
- Media, a camera, Lua scripting, and a handful of desk accessories.

It's built on ESP-IDF 6.1 and LVGL 9.6, and every icon, sound and pattern is drawn by the code.

![The Bench OS desktop](docs/images/1-desktop.png)

| | |
|---|---|
| ![Thermal Camera](docs/images/2-thermal.png) | ![Applications](docs/images/3-applications.png) |
| ![Mesh, with its messages](docs/images/4-mesh.png) | ![About This Computer](docs/images/5-about.png) |

*Screenshots from a Tab5 running the classic fonts, installed locally as described below. Node names and the position are blotted out.*

## What it does

**Desktop**
- Platinum windows: close, zoom and collapse boxes, a grow box, pinstripes, and outline dragging.
- Pop-up window tabs along the bottom edge.
- A menu bar with a system menu, and a control strip (volume, brightness, touch lock, microSD, logging).
- Desktop icons you can drag anywhere; add apps to the desktop from the Applications window.
- Desktop patterns or a picture.
- Sounds, synthesized on the device.
- Mac OS 9–style alerts, an Open dialog, and About This Computer (with memory per app).

**Sensors**
- On the Tab5: the IMU, battery and microphone.
- On an I2C backpack: BMP390, SCD30 (CO₂), ENS161 (air quality) and MLX90640 (thermal camera). These four are only an example. Any mix of sensors that works on the Tab5's I2C bus will do, and [Adding sensors](#adding-sensors) shows how to bring in your own.

Temperatures show in Celsius or Fahrenheit (Control Panels > Date, Time & Units), everywhere at once: charts, the Data Logger and its logs, alerts, Web Sharing and the thermal camera.

Every reading goes into a time-series store that feeds:
- dashboards (line, bar, gauge and stat charts);
- the Data Logger (CSV files, thresholds that sound an alert and mark the chart);
- the Thermal Camera, which records GIFs at up to 32 Hz.

**Mesh:** a Meshtastic node on the USB-A port, with:
- messages, a node list and a map;
- downloads of USGS topo maps for offline use (public domain);
- a Bluetooth bridge, so the Meshtastic phone app can use the node through the Tab5.

**Files and sharing**
- **Files** browses the internal storage, the microSD card and USB drives.
- **USB disk mode** turns the card into a drive on the computer at the USB-C port.
- **Card Setup** shows the card (size, format, how full, speed) and initializes it: it erases a used card, or one the Tab5 can't read (new, exFAT or NTFS), and sets it up as FAT32. It asks first, and refuses while something is using the card.
- **Web Sharing** serves the Tab5 to a browser over Wi-Fi:
  - **Home:** the device's status (battery, memory, storage, network).
  - **Readings:** live values, and charts of the ones you tick (5 minutes to 24 hours) with clock times, a shared tooltip, drag-to-zoom, and Export CSV for the ticked readings over the time shown.
  - **Thermal:** the thermal camera live, up to 8 pictures a second, with hottest, coldest and center readings.
  - **Mesh:** the Meshtastic node (hardware, role, firmware, battery), the phone's Bluetooth link, its position, recent messages, the nodes it has heard, and a map from the card's tiles. It has its own switch, off at first, because it shows where the node is.
  - **Files:** browse the card, preview pictures, text and sound; upload by drag and drop and delete files and folders, if you allow changes on the Tab5.
  - JSON for scripts, too. It shares on the Wi-Fi network the Tab5 has joined, or on a network of the Tab5's own (a WPA2 hotspot whose name and password it shows) for when there's no router around.

**Apps**
- Dashboards, Data Logger, Thermal Camera, Air Quality, Motion and Sound Meter.
- Camera, Media Player (MP3, WAV, MJPEG AVI), Sound Recorder and Picture Viewer (with zoom: double-tap, drag, - and +).
- Mesh and Web Sharing.
- Lua Console, Script Editor and Graph.
- Desk accessories: Calculator, Sticky Notes, Clock, Calendar, Puzzle, Keyboard Viewer and Find File.
- Native apps from the microSD card, such as Doom (below): no rebuild or reflash.

## Building

**You need:**
- ESP-IDF 6.1.
- A Tab5 (revision 1.3 silicon is what it's built and tested on).
- Optionally, the M5 Tab5 keyboard, the sensor backpack, and a Meshtastic node.

```sh
cd firmware
idf.py build
idf.py -p COM5 app-flash        # your Tab5's port
```

**Simulator:** `sim/` builds the same desktop code for Linux or WSL, renders it headless, and takes scripted input. Run it from the repository root:

```sh
cmake -S sim -B build-sim && cmake --build build-sim -j
build-sim/t5sim sim/scripts/m2.txt sim/out      # writes PNG screenshots to sim/out
```

The commands a script can use are listed at the top of `sim/sim_main.c`.

### The original Chicago and Geneva fonts

Bench OS ships with open fonts: Archivo and Obel Mono (SIL OFL). To see it with the classic Mac fonts instead, use them **locally**. They're Apple's and must never be committed.

1. Get the macfonts archive ("Classic Macintosh Typefaces"). Its `Macintosh OS 1-6/OS X/` folder has `Chicago_15.dfont` and the `Geneva_*.dfont` sizes.
2. Convert the bitmap fonts to pixel-exact TrueType files in `design/fonts/local/` (git-ignored):
   ```sh
   python tools/macbitmap_to_ttf.py "<macfonts>/Macintosh OS 1-6/OS X/Chicago_15.dfont" "<macfonts>/Macintosh OS 1-6/OS X/Geneva_12.dfont" design/fonts/local
   ```
3. Bake them with `python tools/bake_fonts.py --local`. This writes `firmware/components/t5fonts/local/` (also git-ignored), which the build prefers whenever it exists.
4. Rebuild. Delete that folder to go back to the open fonts.

## Adding sensors

**The bus.** The backpack is a set of STEMMA QT / Qwiic ports on the Tab5's M5-Bus:
- G3 is SDA and G4 is SCL, at 3.3 V and 400 kHz.
- Bench OS switches on the bus's 5 V supply (`EXT5V_EN`), and the backpack's regulator feeds the ports from it.
- The bus needs pull-up resistors. The backpack has them, and so do most breakout boards.

Any sensor that fits those terms can go on the bus, as long as no two devices share an address. The built-in drivers already use 0x33, 0x53, 0x61 and 0x76/0x77. A sensor can be plugged in or pulled out while the Tab5 runs. Its channels show "off" while the chip is missing, and the BMP390 and sensor files look for it again every two seconds.

**Three ways to add one**, from least work to most:

| | Best for | Rebuild? |
|---|---|---|
| A sensor file | Chips with plain registers: read some bytes, scale them | No |
| A Lua sensor app | Chips that need commands, timing or math | No |
| A built-in C driver | Fast or complicated chips, such as the thermal camera | Yes |

Each way publishes **channels** to the same time-series store. A new channel then works everywhere:
- Dashboards can chart it.
- Alerts can watch it.
- Web Sharing serves it.
- The Data Logger lists it (below).

### A sensor file (no code)

Put a `.toml` file in `/data/sensors/` on the device, or in `sensors/` on the microSD card, and restart. Bench OS polls the chip on a thread of its own. One file describes one chip, with up to four readings; Bench OS loads up to eight files.

This one reads a TI TMP117 temperature sensor:

```toml
# /data/sensors/tmp117.toml
name = "TMP117"              # shown as the channel's source
address = 0x48
interval_ms = 1000           # how often to read (default 1000)
# init = [0x01, 0x02, 0x20]  # optional: bytes written once, before the first reading

[[reading]]                  # one block per value, up to 4
id = "tmp117.temp"           # the channel id: unique, and kept the same so logs and dashboards find it
name = "Board temp"
unit = "°C"
register = 0x00              # read from this register...
# command = [0xFD]           # ...or write these bytes, wait delay_ms, then read
# delay_ms = 10
bytes = 2                    # how many bytes to read (1 to 8)
at = 0                       # where the value starts in those bytes (default 0)
format = "s16be"             # u8 s8 u16be s16be u16le s16le u24be u32be s32be
scale = 0.0078125            # value = raw * scale + offset
offset = 0
decimals = 2
```

The channel's source reads "TMP117 @ 0x48". If the chip stops answering three times in a row, its channels go "off", and Bench OS tries again every two seconds.

### A Lua sensor app

When a reading needs more than a scale and an offset, write a small Lua app with no window. It reads the chip with the `i2c` module and publishes with `sensors`. The **Temp & Humidity** sample, which Bench OS writes to `/data/apps/sht4x/`, is the template. It reads a Sensirion SHT4x (SHT40, SHT41, SHT45):

```toml
# manifest.toml
name = "Temp & Humidity"
version = "1.0"
icon = "air"
permissions = ["i2c", "sensors"]
autostart = true             # start at boot, so the channels are there for the Data Logger
```

```lua
-- main.lua
local ADDR = 0x44
sensors.channel("sht4x.temp", "SHT4x temp", "°C", 2)    -- id, name, unit, decimals
sensors.channel("sht4x.rh", "SHT4x humidity", "%", 1)
local function u16(s, i) return s:byte(i) * 256 + s:byte(i + 1) end
timer.every(2000, function()
  if not i2c.write(ADDR, 0xFD) then return end           -- start a measurement (not there: try later)
  sleep(10)
  local d = i2c.read(ADDR, nil, 6)                       -- nil: no register, just read
  if not d or #d < 6 then return end
  sensors.push("sht4x.temp", -45 + 175 * u16(d, 1) / 65535)
  sensors.push("sht4x.rh", math.max(0, math.min(100, -6 + 125 * u16(d, 4) / 65535)))
end)
```

- **The i2c module:**
  - `i2c.scan()` lists the addresses that answer.
  - `i2c.read(addr, reg, n)` returns a string of `n` bytes, or nil. Pass nil as `reg` to read without a register.
  - `i2c.write(addr, byte, ...)` returns true when the chip acknowledges.
- **Autostart:** open the app once from the system menu (Lua Apps) and allow its permissions. From then on, `autostart = true` starts it at every boot.
- **Running in the background:** an app with no window keeps running while it has a timer.
- **When the app stops:** its channels go "off".

### A built-in C driver

For a chip that needs speed or a lot of code, add a driver to the firmware, next to the existing ones in `firmware/main/`. `sensors.c` (the BMP390) is the simplest to copy, and `air.c` shows two more chips on the same bus.
1. Add the chip to the bus that `sensors_i2c_bus()` returns, with `i2c_master_bus_add_device`.
2. Create its channels with `tsdb_channel(id, name, unit, source, decimals)`.
3. Read it on a task, and call `tsdb_push(ch, now_ms, value)` for each reading.
4. When the chip stops answering, call `tsdb_set_live(ch, false)`, then probe for it again from time to time.
5. Start it from `sensors_start()`, and add the file to `firmware/main/CMakeLists.txt`.

### Logging a sensor

The **Data Logger** lists every channel, yours included, with its live value.
1. Tick the channels to log. New sensors start unticked; only the first few built-in channels are ticked for you.
2. Pick how often to log and where: internal storage or the microSD card.
3. Press **Record**.

Each recording is a new CSV file with one column per ticked channel, and the Logger's Folder button opens the folder. To set an alert, select a channel and enter an Above or Below threshold. From the USB console, `rec start [MS] [CHANNEL...]` logs the channels you name by id, such as `rec start 1000 tmp117.temp sht4x.rh`.

## Writing an app

There are two ways in, and neither needs a reflash.

### A Lua app (no rebuild)

A Lua app is a folder in `/data/apps/` on the device holding a `manifest.toml`, a `main.lua` and an optional `icon.png`. It shows up under Lua Apps in the system menu, and you can write one on the device in the Script Editor.

```toml
# manifest.toml
name = "Hello"
version = "1.0"
icon = "icon.png"          # or one of Bench OS's icon names, e.g. "lua"
permissions = []           # any of: "sensors", "gpio", "i2c", "uart", "files"
```

```lua
-- main.lua
local w = ui.window{ title = "Hello", w = 240, h = 130 }
local lab = w:label("Hello from Lua.")
local n = 0
w:button("Count", function()
  n = n + 1
  lab:set("Tapped " .. n .. (n == 1 and " time" or " times"))
end, true)
```

- **Permissions:** an app asks for the ones it lists the first time it runs, and its sandbox stops it from using any others.
- **Isolation:** each app runs in its own Lua state, with a memory cap.
- **Samples:** on first boot, Bench OS writes Hello, Blinker (GPIO), Serial Terminal (UART), Pressure Trend (sensors) and Temp & Humidity (I2C, [above](#a-lua-sensor-app)) to `/data/apps/`. Start from those.
- **Autostart:** `autostart = true` in the manifest starts an app at boot, once its permissions have been allowed.

### A native app, on the card (no reflash)

**The full guide is [docs/native-apps.md](docs/native-apps.md)**: an app's life, the rules, the SDK, building, installing and debugging. In short:

Apps that need native speed, or a license of their own, are C code compiled for the Tab5 and dropped on the microSD card. **[bench-os-apps](https://github.com/Battleroid/bench-os-apps)** has two: Doom (doomgeneric, GPL-2.0) and Hello, the template.

**Installing one:** copy its folder (an `.elf` file and `manifest.toml`) into the card's `apps` folder, as `/sd/apps/NAME/`. Use USB disk mode or a card reader: Web Sharing refuses uploads there. The app appears in Applications. The first time it opens, Bench OS asks whether you trust it, because a native app runs with full access, unlike a Lua app.

```toml
# manifest.toml
name = "Doom"
main = "doom.elf"
sdk = 1             # the app SDK it was built for: Bench OS refuses any other
icon = "game"       # an icon name, or a PNG in the folder
```

**How it runs:** Bench OS loads the ELF into PSRAM, runs it in place, and calls `bench_app_main`. When the app calls `bench_app_exit`, Bench OS unloads it and gives all its memory back. The next launch is a fresh start.

**Building one:** each app is an ESP-IDF component. Point the firmware build at a checkout of bench-os-apps; every app folder in it builds into `build-apps/apps/NAME/`, ready to copy:

```sh
export BENCH_OS_APPS=/path/to/bench-os-apps     # PowerShell: $env:BENCH_OS_APPS = "..."
idf.py -B build-apps -DSDKCONFIG=build-apps/sdkconfig build
```

```cmake
# hello/CMakeLists.txt
idf_component_register(SRCS "hello.c" REQUIRES t5desk lvgl__lvgl)
bench_app_elf(NAME hello ELF hello.elf FILES manifest.toml)
```

```c
// hello/hello.c
#include <stdio.h>
#include "t5desk/benchapp.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

static char s_self[160];
static void closed(wm_win_t *w) { (void)w; bench_app_exit(s_self); }   /* done: Bench OS unloads it */

__attribute__((visibility("default"))) int bench_app_main(int argc, char **argv)
{
    snprintf(s_self, sizeof s_self, "%s", argv[0]);                     /* who we are, for bench_app_exit */
    wm_win_cfg_t c = { .title = "Hello", .x = -1, .w = 240, .h = 120, .app_name = "Hello", .on_close = closed };
    wm_win_t *w = wm_window(&c);
    ui_label(wm_content(w), "Hello from the card.", T5F_BODY, C_INK);
    return 0;
}
```

- **The SDK** (`t5desk/benchapp.h`):
  - `wm.h`: windows, menus, alerts and full screen.
  - `widgets.h` and `theme.h`: the Platinum controls and colors.
  - `pchart.h` (charts), `tsdb.h` (sensor readings) and `plat.h` (everything that touches the hardware).
  - LVGL, the display plane and audio.
  - libc, FreeRTOS and some of ESP-IDF, listed in `firmware/main/sdk_exports.txt`.
  - An app that uses a name the SDK doesn't export fails to build, rather than failing on the device.
- **Rules:**
  - Start tasks with `bench_app_task` so Bench OS knows when they've ended.
  - Nothing of the app may run after `bench_app_exit`: no timers, callbacks or tasks.
- **Versions:** an app built for one SDK number won't open on another. Rebuild it after a Bench OS update that changes `BENCH_SDK`.
- **Built in instead:** set `BENCH_OS_APPS_BUILTIN=1` to build Doom into the firmware, as before.
- **Licensing:** a native app is a separate file, so the firmware no longer contains GPL code. A firmware image with a GPL app built in is covered by the GPL when you share it.

## Credits

The board drivers come from [tab5os](https://github.com/tab5os/tab5os) (Apache-2.0). Everything Bench OS includes or builds on is listed in [THIRD_PARTY.md](THIRD_PARTY.md), with sources, versions and changes. Mac OS is a trademark of Apple Inc.; Bench OS is an independent project and uses none of Apple's code, artwork or fonts.
