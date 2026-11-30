# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

Bench OS: a Mac OS 9–style desktop OS for the M5Stack Tab5 (ESP32-P4 rev 1.3, 1280×720 panel, M5 keyboard), built on ESP-IDF 6.1 and LVGL 9.6. The repository also holds:
- `bringup/`: the PlatformIO firmware that first tested the I2C sensor backpack.
- `sim/`: a headless PC simulator that runs the same desktop code.
- `design/`: the design spec and fonts.
- `tools/` and `probes/`: host scripts.

Native apps with other licenses (Doom, GPL-2.0, and the Hello template) live in a separate repo, `github.com/Battleroid/bench-os-apps`, checked out next to this one. They run from the microSD card (`/sd/apps/NAME/`), not from the firmware.

## Build and flash (Windows, PowerShell)

```powershell
cd firmware
$env:IDF_TOOLS_PATH="$env:USERPROFILE\.espressif"; . $env:USERPROFILE\esp\esp-idf\export.ps1
idf.py build
idf.py -p COM5 -b 1500000 app-flash
```

**With the optional apps:** use a separate build directory and its own sdkconfig:

```powershell
$env:BENCH_OS_APPS = "C:/Users/Casey/Desktop/bench-os-apps"
idf.py -B build-apps -DSDKCONFIG=build-apps/sdkconfig build
```

- Any app folder there with a `CMakeLists.txt` becomes a component. Each calls `bench_app_elf()` (`t5desk/project_include.cmake`), which links it into `build-apps/apps/NAME/` as a position-independent ELF and fails if it imports a name the SDK doesn't export.
- Install one by copying that folder to `/sd/apps/NAME/`, e.g. `python tools/rxsend.py build-apps/apps/doom/doom.elf /sd/apps/doom/doom.elf`. Opening Applications rescans, then `open native:NAME` works on the console.
- `BENCH_OS_APPS_BUILTIN=1` builds Doom into the firmware the old way, via `bench_apps_register()` overriding a weak default in `t5desk/app.c`.

**Native apps (`main/elfapp_plat.c`, `t5desk/benchapp.h`, `t5desk/apps/native.c`):**
- Espressif's elf_loader 2.1.0 loads them into PSRAM. IDF's PMP marks the PSRAM heap non-executable, so `--wrap=esp_elf_malloc` maps code pages a second time, through the MMU, above the heap. Flush the cache for both addresses around that mapping, or a write-back to an unmapped address raises an MSPI PSRAM error.
- The SDK table (`bench_sdk_syms`) is generated at build time by `tools/gen_sdk_syms.py`: every global in t5desk, LVGL, t5fonts, t5_ui, t5_core and t5_audio, every `plat_*` in `plat.h`, and `main/sdk_exports.txt`. picolibc: no newlib names (`_impure_ptr`, `_ctype_`), and `errno` is thread-local, so apps get it through `bench_errno()` (`benchapp_compat.h`).
- libgcc isn't PIC, so the firmware exports its helpers. Apps link without picolibc's specs (`tools/bench_app_link.py`).
- Bump `BENCH_SDK` when anything apps link against changes shape.
- Console: `elftest PATH [ARGS]` loads, runs and unloads an ELF once.

**Build gotchas:**
- `firmware/components/t5desk/CMakeLists.txt` lists its sources explicitly, so a new file there needs adding to it and then `idf.py reconfigure`. The sim globs its sources.
- `sdkconfig.defaults` only applies to a fresh sdkconfig. When changing Kconfig, also edit the existing `build-apps/sdkconfig` (or `sdkconfig`), then reconfigure.
- Builds use `-Werror`, including `-Wformat-truncation`: size snprintf buffers for the worst case.
- When flashing from a script, keep the full output (`$o = idf.py ... | Out-String`) and count "Hash of data verified". Cutting the output short leaves esptool running.

## Simulator and tests (WSL / Linux)

Run from the repository root, since `plat_path()` maps device paths under `sim/root/`:

```sh
cmake -S sim -B ~/t5sim-build && cmake --build ~/t5sim-build -j8
~/t5sim-build/t5sim sim/scripts/m2.txt sim/out      # one script; PNG shots land in sim/out
```

**Scripts:**
- Script commands are documented at the top of `sim/sim_main.c`: wait, tap, dtap, press, move, release, drag, key, type, shot, open, launch, writefile, rm, probe, rec, scale, icons. Coordinates are screen pixels, as on the device.
- The sim's I2C bus fakes a BMP390 (0x77), a TMP117 (0x48) and an SHT4x (0x44) in `plat_sim.c`; `sensorfile.txt` and `luasensor.txt` use them.
- `sim/root/` is the sim's filesystem. It is gitignored, and state persists between scripts, so a script that changes saved state (for example `/data/desktop.txt`) should `rm` it at the end. A script that copies or moves files should work in a folder it makes with `writefile`, not by row positions in `/sd`.
- `python sim/make_test_media.py` makes the test picture the Picture Viewer scripts open (`/sd/DCIM/Test Landscape.png`).

**Regression:** run every `sim/scripts/*.txt`. Each should exit 0, and its output should contain no `[Error]`, `assert` or segfault lines. LVGL's `invalid magic` errors mean a freed image or draw buffer is still referenced.

**Unit tests:**
- `sh sim/tests/run_mesh_decode.sh [capture.txt]`: the Meshtastic codec.
- `sim/tests/gif_test.c`, checked with `check_gif.py`: the GIF encoder.

## Testing on the device

The USB-Serial-JTAG console (COM5, 115200) is the test harness. Drive it from a Python script with pyserial. Don't pass multi-word console lines as native arguments from PowerShell, which splits them.

**Useful commands:**
- `stats`: fps, render time, internal and PSRAM free.
- `frames`: recent frames with their render times and redrawn areas.
- `windows`, `tasks`, `sensors`.
- `tap X Y [double]`, `drag X1 Y1 X2 Y2 [STEPS] [MS]`, `chord KEY`, `gamekey KEY`.
- `open APP`, `set KEY [VALUE]`, `ls`, `head`, `rm`.
- `web start|stop`, `maps …`, `ble [on|off|trace]`, `disk [SECONDS]`.
- `shot`, read by `tools/shot.py OUT.png`.

**Gotchas:**
- Injected taps are 90 ms, so menu items may need `drag X Y X Y 3 60` for a longer press.
- An RTS reset doesn't always take; `esptool chip-id` hard-resets reliably.
- Captures from `tools/shot.py` can tear while the screen is redrawing.
- Big files go to the device with `tools/rxsend.py` and the `rx` command (about 120 KB/s).

## Architecture

**Layers:**
- **`firmware/components/t5_*`**: board, display, input, audio, camera, USB, storage, Wi-Fi and UI plumbing, taken from tab5os (Apache-2.0). Record the upstream commit and every Bench OS change in `THIRD_PARTY.md`. `t5_compat` stubs the tab5os pieces Bench OS doesn't use.
- **`firmware/components/t5desk/`**: the desktop, in portable C on LVGL. It reaches hardware only through `include/t5desk/plat.h`, implemented by `firmware/main/plat_esp.c` (plus `*_plat.c`) on the device and `sim/plat_sim.c` in the simulator. Anything new the desktop needs from the hardware goes in `plat.h` with both implementations.
  - `wm.c` (windows, desktop icons, wallpaper, control strip) and `menu.c` (the menu bar).
  - `widgets.c` and `theme.c` (the Platinum controls), `icons.c` (procedural icons), `opendlg.c` (the Open dialog).
  - `pchart.c` (charts, cached into canvases) and `tsdb.c` (the time-series store sensors push to). `rec.c` logs to CSV; `alerts.c` handles thresholds.
  - `apps/*.c` (each registers an `app_t`), `lua/` (the Lua 5.4 app runtime), `mesh/` (its own Meshtastic protobuf codec; no GPL `.proto` files).
- **`firmware/main/`**: the device side.
  - Sensor drivers: `air.c` (SCD30, ENS161), `thermal.c` (MLX90640), `onboard.c` (IMU, battery, mic).
  - Services: `web_plat.c` (Web Sharing), `maps_plat.c` (USGS tile downloads), `ble_bridge.c` (Meshtastic Bluetooth bridge through the C6's radio, via ESP-Hosted HCI and NimBLE).
  - `sound.c` (synthesized UI sounds) and `console.c`.

**Points and memory:**
- Layout uses points. `PT()` converts to pixels at the UI scale (2× by default); at 2× the screen is 640×360 points.
- Internal RAM is scarce, with a floor of about 120 KB. Mark big static buffers `PSRAM_BSS` and put large allocations in PSRAM.

**Demand-driven sensors:**
- Expensive sensors (the thermal camera, the mic) run only while a chart, the recorder or an alert uses their channel (`tsdb_touch` / `tsdb_seen`).
- `plat_exclusive()` (full-screen games) pauses sensors, logging and alerts.
- Temperature units: channels whose unit is "°C" are stored in Celsius, and tsdb's readers (`tsdb_info`, `tsdb_last`, `tsdb_query`) return the unit chosen in Control Panels. Writers always push Celsius. Alert thresholds are kept in Celsius too. An app with Celsius values of its own (the thermal camera) uses `tsdb_temp()` and `tsdb_temp_unit()`. The `temp_f` setting applies at startup or from the panel; `set temp_f` on the console only changes the saved value.
- User sensors come in three ways, all publishing to tsdb: `sensorfile.c` (TOML files in `/data/sensors/` and `/sd/sensors/`), Lua apps with `autostart = true` (`lrt_autostart`), and C drivers in `firmware/main/`. `app.c` starts the first two 3 s after boot. Each channel takes about 70 KB of PSRAM, up to `TSDB_MAX_CH` (64).

**Display:** video, camera and Doom frames go through `t5_plane`, where the PPA scales straight into the framebuffer. The fast path needs the plane on `lv_screen_active()`, wholly on screen and opaque.

## Performance and LVGL pitfalls learned here

- A tiled background is drawn one tile at a time. Use large tiles; the wallpaper uses 128 px and the title-bar stripes 256×30.
- `lv_obj_move_foreground` and `lv_obj_move_to_index` invalidate the whole parent; on `lv_layer_top` that's the full screen.
- LVGL's PPA image path syncs the whole source image from cache on each blit, so drawing a large image in small strips is slow.
- An overflow-visible child is drawn only within the parent's ext draw size (`LV_EVENT_REFR_EXT_DRAW_SIZE`).
- `lv_canvas_set_draw_buf(NULL)` is a no-op: set the new buffer before destroying the old one. Free buffers after the object is gone (`lv_async_call`), and detach event callbacks that hold freed state.
- `wm_fit_height` sizes a window to its content, so labels that wrap need a fixed width before it's called.

## USB-C and the coprocessor

- **USB-C disk mode** (`t5_usb/usbc.c`) swaps the full-speed PHY from USB-Serial-JTAG to TinyUSB mass storage. The log line written right after the PHY returns is load-bearing: diverting logs then leaves the console dead until a hard reset.
- **C6 Wi-Fi/BT coprocessor:** it runs ESP-Hosted 1.4.1 while the host side is 3.1. It doesn't answer 3.x's Bluetooth controller RPCs, so `ble_bridge.c` sets `bring_up_controller = false`.
- **Bluetooth pairing** uses legacy passkey: Secure Connections fails its DHKey check under IDF 6.1.
- **The hotspot** (`t5_wifi_hotspot`, `wifi hotspot on|off` on the console) runs the C6 in APSTA mode, which the 1.4.1 firmware supports. It isn't `PW_CONNECTED`: that still means a joined network with internet. Never log or print its password.

## Rules for this repository

- **Fonts and Apple assets:** Apple fonts (Chicago, Geneva) are local only, in `design/fonts/local/` and `firmware/components/t5fonts/local/`, which are gitignored; `t5fonts` prefers `local/` when it exists. `tools/bake_fonts.py` bakes the open set (committed) or the local set (`--local`). Never commit Apple assets, names or trademarks: say "system menu", and keep icons original.
- **Privacy:** keep the owner's location, node names and anything else personal out of the repository and out of committed screenshots.
- **Writing style:** UI text and comments use American spelling and plain wording.
- **Third-party code:** list vendored code in `THIRD_PARTY.md` with its source commit, hashes and license, and record every change made to tab5os files there.
- **Editing C from scripts:** Python run through Bash heredocs mangles `\n`, `\x..` and `\0` inside C string literals. Use the Edit tool for lines with escape sequences, and check after scripted edits.
