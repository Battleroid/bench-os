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
| ![Mesh, with its map](docs/images/4-mesh.png) | ![About This Computer](docs/images/5-about.png) |

*Screenshots from the simulator, with the open fonts and made-up sensor and mesh data.*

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
- On an I2C backpack: BMP390, SCD30 (CO₂), ENS161 (air quality) and MLX90640 (thermal camera).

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
- **Web Sharing** serves the card's files and the live readings as a web page and JSON over Wi-Fi.

**Apps**
- Dashboards, Data Logger, Thermal Camera, Air Quality, Motion and Sound Meter.
- Camera, Media Player (MP3, WAV, MJPEG AVI), Sound Recorder and Picture Viewer.
- Mesh and Web Sharing.
- Lua Console, Script Editor and Graph.
- Desk accessories: Calculator, Sticky Notes, Clock, Calendar, Puzzle, Keyboard Viewer and Find File.
- Optional apps such as Doom (below).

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

## Writing an app

There are two ways in.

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
- **Samples:** on first boot, Bench OS writes Hello, Blinker (GPIO), Serial Terminal (UART) and Pressure Trend (sensors) to `/data/apps/`. Start from those.

### A C app, built into the firmware

Apps that need native speed or a different license live in **[bench-os-apps](https://github.com/Battleroid/bench-os-apps)**, which already has Doom (doomgeneric, GPL-2.0). Each app is an ESP-IDF component. Point the build at a checkout, and every app folder in it is built in:

```sh
export BENCH_OS_APPS=/path/to/bench-os-apps     # PowerShell: $env:BENCH_OS_APPS = "..."
idf.py -B build-apps -DSDKCONFIG=build-apps/sdkconfig build
```

A minimal app:

```cmake
# hello/CMakeLists.txt
idf_component_register(SRCS "hello.c" REQUIRES t5desk lvgl__lvgl WHOLE_ARCHIVE)
```

```c
// hello/hello.c
#include "t5desk/app.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

static void hello_open(const char *arg)
{
    (void)arg;
    wm_win_cfg_t c = { .title = "Hello", .x = -1, .w = 240, .h = 120, .app_name = "Hello" };
    wm_win_t *w = wm_window(&c);
    ui_label(wm_content(w), "Hello from C.", T5F_BODY, C_INK);
}
static const app_t HELLO = { "hello", "Hello", "app", hello_open, APP_APPLICATION };
void bench_apps_register(void) { app_register(&HELLO); }
```

- **The API:**
  - `wm.h`: windows, menus, alerts and full screen.
  - `widgets.h` and `theme.h`: the Platinum controls and colors.
  - `pchart.h`: charts.
  - `tsdb.h`: sensor readings.
  - `plat.h`: everything that touches the hardware.
- **Look at the existing apps:** `firmware/components/t5desk/apps/` has plenty of them.
- **Registering more than one app:** `bench_apps_register()` replaces an empty default in Bench OS. A second app in bench-os-apps needs a small shared registrar that calls each app's own register function (see its README).
- **Licensing:** a firmware image that includes a GPL app is covered by the GPL when you share it.

## Credits

The board drivers come from [tab5os](https://github.com/tab5os/tab5os) (Apache-2.0). Everything Bench OS includes or builds on is listed in [THIRD_PARTY.md](THIRD_PARTY.md), with sources, versions and changes. Mac OS is a trademark of Apple Inc.; Bench OS is an independent project and uses none of Apple's code, artwork or fonts.
