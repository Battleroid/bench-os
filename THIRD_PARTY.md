# Third-party code and assets

| What | Where | License |
|---|---|---|
| tab5os components (`t5_core`, `t5_pins`, `t5_bsp`, `t5_i2c`, `t5_display`, `t5_input`, `t5_storage`, `t5_ui`, `t5_audio`, `t5_time`, `t5_usb`, `t5_camera`, `esp_driver_ppa`); IMU/power headers in `t5_compat`; the camera tuning file `firmware/camera/sc202cs_tab5.json` | `firmware/components/`, `firmware/camera/` | Apache-2.0, `firmware/components/LICENSE.tab5os`. Source commit: `firmware/components/TAB5OS_COMMIT` |
| Lua 5.4.7, unmodified (`lua.c` and `luac.c` left out) | `firmware/components/lua/` | MIT, `firmware/components/lua/LICENSE.txt` |
| Obel Mono | `design/fonts/ObelMono-*.woff2`, baked into `firmware/components/t5fonts/` | SIL OFL 1.1, `design/fonts/OFL.txt` |
| Archivo | `design/fonts/src/Archivo-VF.ttf`, baked into `firmware/components/t5fonts/` | SIL OFL 1.1, `design/fonts/src/Archivo-OFL.txt` |
| LVGL, ESP-IDF and managed components (USB host classes, esp_video, esp_cam_sensor, esp_h264, TinyUSB) | fetched at build time | MIT and Apache-2.0 |

Changes to the tab5os files:
- `t5_ui` drops the Material layer (`ui_md.c`) and USB HID input (`hid_input.c`).
- IMU auto-rotate, power hooks, idle activity and autosave are stubbed in `t5_compat`.
- `t5_usb` and `t5_camera` depend on `t5_compat` instead of `t5_power`.
