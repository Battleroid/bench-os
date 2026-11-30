# Writing native apps for Bench OS

A native app is C compiled for the Tab5 and kept on the microSD card. You copy it over and open it,
with no rebuilding or reflashing of Bench OS. It runs at full speed, uses the same toolkit as the
built-in apps, and can be under any license, because it isn't part of the firmware.

Bench OS also runs **Lua apps**, which are simpler and sandboxed (see the [README](../README.md#a-lua-app-no-rebuild)). Pick a native app when you need speed (a game, signal processing), direct use of the display plane or audio, or code that already exists in C.

The examples live in **[bench-os-apps](https://github.com/Battleroid/bench-os-apps)**:
- `hello/`: the smallest app, a window with a button. Start from this one.
- `doom/`: a big one. It has a task of its own, full screen through the display plane, sound, and files on the card.

## Quick start

1. Copy `bench-os-apps/hello` to a new folder in your checkout of bench-os-apps, say `notes/`. Rename the files and the names inside them.
2. Build the firmware with the apps folder pointed at:
   ```powershell
   cd firmware
   $env:BENCH_OS_APPS = "C:/path/to/bench-os-apps"
   idf.py -B build-apps -DSDKCONFIG=build-apps/sdkconfig build
   ```
   Your app comes out in `build-apps/apps/notes/`: `notes.elf` and `manifest.toml`.
3. Copy that folder to the card as `/sd/apps/notes/`. Use USB disk mode, a card reader or the console (below). Web Sharing won't take files into `apps`.
4. Open **Applications** on the Tab5. Your app is there. The first time you open it, Bench OS asks whether you trust it.

You only need to reflash when you change Bench OS itself. Changing your app means rebuilding and copying its folder again.

## The app's folder

```
/sd/apps/notes/
  manifest.toml
  notes.elf
  icon.png        (optional)
```

```toml
# manifest.toml
name = "Notes"          # shown in Applications and the menu bar
version = "1.0"
main = "notes.elf"      # the file to load: a name in this folder
sdk = 1                 # the app SDK it was built against (BENCH_SDK in t5desk/benchapp.h)
icon = "app"            # an icon name ("app", "game", "sd", "web"...), or a PNG in the folder
```

If the manifest has no `icon`, Bench OS uses `icon.png` from the folder, or a generic app icon.

## An app's life

```c
#include <stdio.h>
#include "t5desk/benchapp.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

static char s_self[160];
static wm_win_t *s_win;

static void closed(wm_win_t *w)
{
    (void)w;
    s_win = NULL;
    bench_app_exit(s_self);                       /* done: Bench OS unloads it a moment later */
}

__attribute__((visibility("default"))) int bench_app_main(int argc, char **argv)
{
    if (s_win) { wm_focus(s_win); return 0; }      /* opened again while it's open */
    snprintf(s_self, sizeof s_self, "%s", argv[0]);
    wm_win_cfg_t c = { .title = "Notes", .x = -1, .w = 300, .h = 200, .app_name = "Notes", .on_close = closed };
    s_win = wm_window(&c);
    ui_label(wm_content(s_win), argc > 1 ? argv[1] : "Nothing open.", T5F_BODY, C_INK);
    return 0;
}
```

1. **Loading.** When the app opens, Bench OS checks its `sdk` number, asks once whether to trust it, loads the ELF into PSRAM and resolves its imports. If it uses a name the firmware doesn't export, it won't load, and the console names what's missing.
2. **`bench_app_main(argc, argv)`** runs on the UI task.
   - `argv[0]` is the app's own path (`/sd/apps/notes/notes.elf`). Keep a copy: it's who you are when you call `bench_app_exit` and `bench_app_task`.
   - `argv[1]` is what to open (a file path), when there is one; otherwise `argc` is 1.
   - Make your windows and return quickly. Don't do slow work here: start a task (below).
3. **Running.** Your code runs from window callbacks, LVGL events, timers and your own tasks, like any built-in app.
4. **Opening again** while it's loaded calls `bench_app_main` again, with no reload. Focus your window, or open the new file.
5. **`bench_app_exit(self)`.** Call it when you're done, usually from your window's `on_close`. Bench OS unloads the app once the tasks you started with `bench_app_task` have ended, and gives its memory back.
6. **Next time** is a fresh load: every global starts over.

An app that never calls `bench_app_exit` stays loaded until a restart. That's allowed: Doom does it while a game is paused with its window closed.

## The rules

Bench OS frees the app's **code and globals** when it unloads it. Everything else is yours to clean up first:

- **Nothing of yours may run after `bench_app_exit`.**
  - Delete your timers (`lv_timer_delete`).
  - Close your windows (`wm_close`), which takes their event callbacks with them.
  - Give the keyboard back (`plat_raw_keys(NULL, NULL)`).
  - Leave full screen (`wm_fullscreen_end`).
  - Release display planes (`t5_plane_release`).
  - Close audio streams (`t5_audio_out_close`).
- **Free what you allocated.** Memory from `malloc` or `heap_caps_malloc` isn't freed for you, and neither are semaphores, queues or open files.
- **Tasks:** start them with `bench_app_task` and let them return, so Bench OS knows when they're gone. A task you made with `xTaskCreate` must be deleted by you before you exit.
- **LVGL belongs to the UI task.** From any other task, hand UI work over with `plat_ui_async(fn, arg)`.
- **Settings keys are shared.** `plat_setting_get` and `plat_setting_set` use one namespace for everything, with keys of 15 characters at most, so prefix yours (`"notes.font"`).

## What you can use (the SDK)

The SDK is everything the firmware exports to apps. Each build checks your imports against it.

| Area | Headers | What's in it |
|---|---|---|
| Windows, menus, alerts | `t5desk/wm.h` | `wm_window` (with `wm_win_cfg_t`: menus, `on_close`, `on_key`, `on_resize`), `wm_content`, `wm_focus`, `wm_close`, `wm_alert_kind`, `wm_help`, `wm_fullscreen_begin`/`_end`, `wm_icon` |
| Controls | `t5desk/widgets.h`, `t5desk/theme.h` | `ui_button`, `ui_check`, `ui_radios`, `ui_popup`, `ui_slider`, `ui_field`, `ui_progress`, `ui_group`, `ui_labeled`, `ui_label`, `ui_tabs`, `ui_scrollview`; fonts `T5F_*`, colors `C_*`, and `PT()` for points |
| LVGL 9.6 | `lvgl.h` | All of it: every LVGL function is exported |
| Charts | `t5desk/pchart.h` | `pchart_create(parent, &(pc_cfg_t){ .type = PC_LINE, .ch = { "bmp390.temp" }, .ns = 1, .window_s = 600 })` |
| Sensors | `t5desk/tsdb.h` | `tsdb_find`, `tsdb_last`, `tsdb_query`, `tsdb_info`. Your own channels: `tsdb_channel` and `tsdb_push`, which then show up in Dashboards, the Data Logger and Web Sharing |
| The hardware, portably | `t5desk/plat.h` | Files (`plat_path`, `plat_mkdir`, `plat_volume_space`), sound (`plat_sound`), settings, time (`plat_ms`, `plat_time_local`), keys (`plat_raw_keys`), I2C, GPIO, UART, Wi-Fi status, pictures (`plat_jpeg_decode`) |
| Display plane | `t5_core/plane.h`, `t5_ui/plane.h` | Frames straight to the screen, scaled by the PPA: `t5_plane_new`, `t5_ui_plane_create`, `t5_plane_post` (see Doom) |
| Audio | `t5_audio/audio.h` | `t5_audio_out_open_usage`, `t5_audio_out_write`, `t5_audio_out_close` |
| The app API | `t5desk/benchapp.h` | `bench_app_main`, `bench_app_exit`, `bench_app_task` |
| libc, libm | standard headers | strings, stdio and files, `malloc`, `qsort`, `setjmp`, time, and math in `double` and `float` |
| FreeRTOS, ESP-IDF | `freertos/*.h`, `esp_heap_caps.h`, `esp_timer.h` | Tasks, queues, semaphores, `heap_caps_*`, `esp_timer_get_time`, `esp_cache_msync`, `esp_log` |

The exact list beyond the t5desk, LVGL, display and audio libraries is in [`firmware/main/sdk_exports.txt`](../firmware/main/sdk_exports.txt).

**Useful details:**
- **Temperatures** from `tsdb` arrive in the unit chosen in Control Panels (°C or °F), and `tsdb_info` names it. Push Celsius always.
- **Big buffers** belong in PSRAM: `heap_caps_malloc(n, MALLOC_CAP_SPIRAM)`. Internal RAM is scarce.
- **Paths:** the card is `/sd`, internal storage is `/data`. Pass paths through `plat_path` before `fopen`, so the same code works in the simulator. Your own folder is `argv[0]` without its file name.
- **Printing:** `printf` and `ESP_LOGx` go to the USB console.

## What isn't there

- **Thread-local variables.** The loader can't give an app any. `errno` works, because every app file includes `benchapp_compat.h`, which routes it through the firmware. Don't declare `__thread` variables of your own.
- **C++** is untested. Write apps in C.
- **Most of ESP-IDF** (drivers, Wi-Fi, Bluetooth) isn't exported. Use `plat.h`, which is the portable way and the one the simulator understands.
- **Names the SDK lacks** fail the build with a list. To add one, put it in `firmware/main/sdk_exports.txt` and rebuild and reflash the firmware. The new name then exists only on firmware that has it.

## Building, in detail

Your app is an ESP-IDF component in a folder of bench-os-apps:

```cmake
# notes/CMakeLists.txt
idf_component_register(SRCS "notes.c" REQUIRES t5desk lvgl__lvgl)   # no WHOLE_ARCHIVE
bench_app_elf(NAME notes ELF notes.elf FILES manifest.toml icon.png)
```

`bench_app_elf` (Bench OS's `t5desk/project_include.cmake`) does the following:
- Compiles the component as position-independent code with hidden symbols, and no small-data section (the `gp` register belongs to the firmware).
- Links it into `build-apps/apps/NAME/NAME.elf`, with `bench_app_main` as its entry point. That's why the entry needs `visibility("default")`.
- Copies `FILES` next to it.
- Checks every import against the SDK.

Add `REQUIRES` for the headers you use: `t5_audio` for sound, `t5_core` and `t5_ui` for display planes, `esp_timer`, and so on. Your sources can include `-include` headers of their own, the way Doom includes `doom_compat.h`.

The simulator can't run native apps (they're RISC-V code), but it lists them and says so. Test the UI's logic in a built-in app or a Lua app first if that's faster, then on the Tab5.

## Installing

- **USB disk mode** (long-press the desktop's microSD icon, then **Share over USB-C...**, or the console's `disk`) turns the card into a drive on your computer. Copy the folder into `apps`, then eject the drive.
- **A card reader** works the same way.
- **The console**, for quick turns while you're developing:
  ```powershell
  python tools/rxsend.py firmware/build-apps/apps/notes/notes.elf /sd/apps/notes/notes.elf
  python tools/rxsend.py firmware/build-apps/apps/notes/manifest.toml /sd/apps/notes/manifest.toml
  ```
  Then open Applications (which looks for new apps), or type `open native:notes` on the console.

## Debugging

- **The console** (USB-C, 115200) shows your `printf` output. When an app loads it says how much PSRAM it took and how long loading took. When it unloads it says what came back. If a name is missing it names it.
- **"It needs something this version of Bench OS doesn't have"** means an import the firmware lacks. The build check should have caught it, unless the app was built against newer firmware.
- **`elftest PATH [ARGS]`** on the console loads an ELF, runs its entry once and unloads it. It's handy for small tests that don't open windows.
- **A crash takes Bench OS down.** The Tab5 restarts, and the console shows where. To decode an address inside your app:
  1. Subtract the load address from the console's "loaded ... at 0x..." line.
  2. Run `riscv32-esp-elf-addr2line -pf -e build-apps/apps/notes/notes.elf.debug <offset>`.
  3. That `.debug` file is the unstripped copy the build keeps next to the app. Don't copy it to the card.
- **About This Computer** shows how much memory a loaded app holds.

## Versions

`BENCH_SDK` in `t5desk/benchapp.h` is the app SDK's version: 1 today. It goes up when something apps compile against changes shape, such as a struct or a function's arguments. Then apps built for the old number won't open until they're rebuilt, so they can't crash on a mismatch. Adding new functions doesn't change it.

## Licensing

A native app is a separate file that the firmware loads at run time. Its license is its own: Doom is GPL-2.0, and the Bench OS firmware contains none of it. If you build an app into the firmware instead (`BENCH_OS_APPS_BUILTIN=1`), a firmware image with a GPL app in it is covered by the GPL when you share it.
