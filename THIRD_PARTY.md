# Third-party code and assets

| What | Where | License |
|---|---|---|
| tab5os components (`t5_core`, `t5_pins`, `t5_bsp`, `t5_i2c`, `t5_display`, `t5_input`, `t5_storage`, `t5_ui`, `t5_audio`, `t5_time`, `t5_usb`, `t5_camera`, `t5_battery`, `t5_imu`, `esp_driver_ppa`); power headers in `t5_compat`; `t5_wifi/hosted_compat.c`; the C6 bring-up in `t5_wifi/wifi.c` follows tab5os `t5_net/net.c`; the camera tuning file `firmware/camera/sc202cs_tab5.json` | `firmware/components/`, `firmware/camera/` | Apache-2.0, `firmware/components/LICENSE.tab5os`. Source commit: `firmware/components/TAB5OS_COMMIT` |
| Lua 5.4.7, unmodified (`lua.c` and `luac.c` left out) | `firmware/components/lua/` | MIT, `firmware/components/lua/LICENSE.txt` |
| minimp3 (lieff/minimp3 at `48e3a085f0e1a99446b34614e1e7f17f09dc2e82`), unmodified headers; sha256 `minimp3.h` eb4b4481…875a, `minimp3_ex.h` ec1240ad…edcf | `firmware/components/minimp3/` | CC0 1.0, `firmware/components/minimp3/LICENSE` |
| Melexis MLX90640 driver (melexis/mlx90640-library at `f6be7ca1d4a55146b705f3d347f84b773b29cc86`), unmodified; sha256 `MLX90640_API.c` 2c896fdd…4b075f, `MLX90640_API.h` 6cf506c4…67d6, `MLX90640_I2C_Driver.h` 9def89b1…79d3 (full hashes in `SOURCE.txt`) | `firmware/components/mlx90640/` | Apache-2.0, `firmware/components/mlx90640/LICENSE` |
| Obel Mono | `design/fonts/ObelMono-*.woff2`, baked into `firmware/components/t5fonts/` | SIL OFL 1.1, `design/fonts/OFL.txt` |
| Archivo | `design/fonts/src/Archivo-VF.ttf`, baked into `firmware/components/t5fonts/` | SIL OFL 1.1, `design/fonts/src/Archivo-OFL.txt` |
| LVGL, ESP-IDF and managed components (USB host classes, esp_video, esp_cam_sensor, esp_h264, TinyUSB, esp_hosted 3.1.0) | fetched at build time | MIT and Apache-2.0 |
| Espressif elf_loader 2.1.0 (`espressif/elf_loader`, pinned in `firmware/main/idf_component.yml`; component hash fdd94675…38be1 in `dependencies.lock`), unmodified: runs apps from the microSD card. Its allocator for code is wrapped at link time (`main/elfapp_plat.c`) to give an executable mapping of PSRAM | fetched at build time | Apache-2.0 |

Not included, but used:
- **Meshtastic.** Bench OS talks to a Meshtastic node with its own small protobuf codec (`t5desk/mesh/`), written from the field numbers in Meshtastic's public documentation and checked against a real node's frames. None of Meshtastic's GPL-3.0 `.proto` files or generated code is copied in.
- **Map tiles.** `tools/maptiles.py` fetches the USGS National Map "USGSTopo" base map, which USGS publishes as public domain, onto a microSD card. The map credits "U.S. Geological Survey, National Geospatial Program" on screen, as USGS asks. No tiles are in this repository.

Changes to the tab5os files:
- `t5_ui` drops the Material layer (`ui_md.c`) and USB HID input (`hid_input.c`).
- Power hooks, idle activity, autosave and the power calls `t5_battery` makes (low power, charge mode, soft off) are stubbed or reimplemented in `t5_compat`; soft off pulses `PWROFF_PULSE` the way tab5os does.
- `t5_usb`, `t5_camera` and `t5_battery` depend on `t5_compat` instead of `t5_power`.
- `t5_battery/battery_hw.c` borrows the chip temperature sensor's handle from Bench OS (it can only be installed once).
- `t5_audio/decode.c` decodes MP3 through minimp3; the player task's stack grew for it.
- `t5_imu/bmi270.c` also turns on and reads the gyro (100 Hz, +-1000 dps) for a 6-axis reading; `bmi270_config.c` is Bosch Sensortec's BMI270 configuration file (BSD-3-Clause, its notice kept). The IMU stubs left `t5_compat`, and the UI's auto-rotate is turned off (the keyboard fixes which way is up).
- `t5_camera/camera.c` puts the ISP's red and blue gains back to 1 before each stream start. On P4 revisions before v3, esp_video folds those gains into the color matrix and keeps the last session's values, so the camera could refuse to start (the ISP rejects matrix values past 4).
- `t5_storage`: SD formatting picks FAT32 clusters for the card's size (32 KB from 8 GB up, 16 KB below, through `esp_vfs_fat_sdcard_format_cfg`), can format a card that answers but won't mount (`t5_storage_hw_sd_mount_format`, for Card Setup), and `t5_sd_info_t` reports the filesystem type and cluster size.
- `t5_usb/usbc.c` gives the SD card back after 20 seconds with no computer using it (unplugged, or a host that never mounted it), so USB disk mode can't strand the card.
- `t5_wifi/wifi.c` (after tab5os `t5_net/net.c`) adds a hotspot. It runs the C6 as a WPA2 access point beside the station, with a random password made once and sealed in NVS, for Web Sharing without a router.
