#pragma once
/* What the desktop needs from the platform. Implemented by firmware/main/plat_esp.c on the
 * device and sim/plat_sim.c in the PC simulator. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "lvgl.h"

/* Big static buffers that only the CPU touches go to PSRAM on the device (internal RAM is the
 * scarce one): mark them PSRAM_BSS. Zero-filled at start like any .bss. */
#if defined(ESP_PLATFORM)
#include "esp_attr.h"
#define PSRAM_BSS EXT_RAM_BSS_ATTR
#else
#define PSRAM_BSS
#endif

void plat_sound(const char *event);                 /* "click", "open", "close", "collapse", "alert", "trash", ... */
int plat_setting_get(const char *key, int def);     /* persisted ints (keys <= 15 chars) */
void plat_setting_set(const char *key, int value);
void plat_time_text(char *buf, size_t n);           /* "9:54 PM" (or "21:54" with setting "h24"), "--:--" unset */
/* Wall clock for Date & Time: local broken-down time (false while unset), set it from local
 * time, and the time-zone list. */
bool plat_time_local(int *year, int *mon, int *day, int *hour, int *min);
void plat_time_set_local(int year, int mon, int day, int hour, int min);
int plat_tz_count(void);
const char *plat_tz_name(int i);
int plat_tz_current(void);
void plat_tz_set(int i);
uint32_t plat_ms(void);
void plat_set_brightness(int percent);
void plat_set_volume(int percent);
/* Volumes for Files and the control strip: mount path, label, sizes in bytes. */
typedef struct { const char *path, *label, *icon; bool removable; } plat_volume_t;
int plat_volumes(const plat_volume_t **out);       /* those present now */
int plat_volumes_all(const plat_volume_t **out);   /* every volume that can appear (desktop icons) */
bool plat_volume_present(const char *path);
bool plat_volume_eject(const char *path);          /* removable volumes: unmount so it can be pulled */
/* USB disk mode: the microSD card becomes a drive on the computer at the USB-C port (the console
 * goes away meanwhile). It ends when the computer ejects it, or on plat_disk_mode_stop. */
bool plat_disk_mode_start(char *err, size_t n);
void plat_disk_mode_stop(void);
bool plat_disk_mode(void);
bool plat_volume_space(const char *path, uint64_t *total, uint64_t *free_bytes);
/* The microSD card, for Card Setup (apps/cardsetup.c). */
enum { PLAT_CARD_NONE, PLAT_CARD_OK, PLAT_CARD_UNREADABLE, PLAT_CARD_USB, PLAT_CARD_EJECTED };
typedef struct {
    int state;                 /* PLAT_CARD_*: UNREADABLE is a card that answers but won't mount (new, exFAT, NTFS) */
    char product[8];           /* the card's own name for itself, "SD64G" */
    uint64_t total, free;      /* bytes, when it's mounted */
    uint32_t capacity_mb, khz, cluster;
    int bus_width;
    char fs[8];                /* "FAT32" */
} plat_card_t;
void plat_card_info(plat_card_t *c);
/* Erases the card as FAT32 (any card that answers, readable or not). Blocks for seconds to a
 * minute: from a thread. False with err when it can't (something is using the card). */
bool plat_card_format(char *err, size_t n);
void plat_restart(void);
/* Memory and processor use for About This Computer. cpu[] is each core's busy percentage since
 * the previous call (UI task). */
typedef struct {
    size_t int_total, int_free, int_largest;     /* internal RAM */
    size_t ps_total, ps_free, ps_largest;        /* PSRAM */
    int ncpu, cpu[2];
    uint32_t uptime_s;
    const char *chip;                            /* "ESP32-P4 rev 1.3, 360 MHz" */
} plat_usage_t;
void plat_usage(plat_usage_t *u);

/* Wi-Fi (the Network panel). Calls return at once; the work happens elsewhere, so poll status
 * and results. join: pass NULL for a saved network's password (or an open network). */
enum { PW_OFF, PW_STARTING, PW_IDLE, PW_CONNECTING, PW_CONNECTED, PW_FAILED };
typedef struct {
    int state;                      /* PW_* */
    bool enabled, time_synced;
    char ssid[33], ip[16], error[64], c6[32];
    int rssi;
} plat_wifi_status_t;
typedef struct { char ssid[33]; int rssi; bool secured, saved; } plat_wifi_ap_t;
void plat_wifi_status(plat_wifi_status_t *s);
/* Native apps (elfapp_plat.c, t5desk/benchapp.h): run loads the ELF the first time and calls its
 * entry with arg (or NULL); while it's loaded, the entry again. False with err when it can't (the
 * simulator never can). memory: the PSRAM a loaded one took, 0 when it isn't loaded. */
bool plat_app_run(const char *elf_path, const char *arg, char *err, size_t n);
size_t plat_app_memory(const char *elf_path);
/* The hotspot: a Wi-Fi network of the Tab5's own (WPA2), for Web Sharing with no router around.
 * It isn't a connection to the internet: PW_CONNECTED still means a joined network. */
typedef struct { bool on, up; int clients; char ssid[33], pass[65], ip[16]; } plat_hotspot_t;
void plat_hotspot(bool on);
void plat_hotspot_status(plat_hotspot_t *s);   /* pass is for the screen only: never log it */
/* Web Sharing (web_plat.c): a read-only web server for the card's files and the readings, on the
 * joined Wi-Fi network and on the hotspot. start: false with err when there's neither or it
 * couldn't start; calling it again while running changes what's shared. */
typedef struct { bool running, files, metrics; uint32_t requests; char ip[16], hotspot_ip[16]; } plat_web_status_t;
bool plat_web_start(bool files, bool metrics, char *err, size_t n);
void plat_web_allow_upload(bool on);           /* visitors may add new files to the card (never change or delete one) */
void plat_web_allow_mesh(bool on);             /* the Mesh page: messages, nodes, the node's position and the map's tiles */
void plat_web_stop(void);
void plat_web_status(plat_web_status_t *s);
/* The Bluetooth bridge (ble_bridge.c): the Meshtastic phone app uses the node on the USB-A port
 * through the Tab5. */
typedef struct { bool on, ready, connected; uint32_t to_phone, from_phone, dropped; } plat_ble_status_t;
bool plat_ble_bridge(bool on, char *err, size_t n);
void plat_ble_bridge_status(plat_ble_status_t *s);
/* Map downloads (maps_plat.c): USGS Topo tiles for some areas (t5desk/maptile.h) onto the card, on
 * a task of its own. False with err when not on Wi-Fi, no card, or too many tiles. */
#include "t5desk/maptile.h"
typedef struct { bool running, finished, canceled; uint32_t total, done, fetched, skipped, blank, failed; uint64_t bytes; char error[80]; } plat_map_status_t;   /* skipped: on the card already; blank: no map there */
bool plat_maps_download(const map_area_t *areas, int n, char *err, size_t en);
void plat_maps_cancel(void);
void plat_maps_status(plat_map_status_t *s);
void plat_wifi_enable(bool on);
void plat_wifi_scan(void);
bool plat_wifi_scanning(void);
int plat_wifi_results(plat_wifi_ap_t *out, int max);    /* strongest first */
void plat_wifi_join(const char *ssid, const char *pass, bool remember);
void plat_wifi_leave(void);
void plat_wifi_forget(const char *ssid);
void plat_wifi_antenna(bool external);   /* the radio's RF switch: the built-in antenna, or the external connector (Wi-Fi and Bluetooth both) */

/* The USB-A port's serial device (a Meshtastic node), one user at a time. read waits up to
 * timeout_ms and returns the bytes it got, or -1 once the device has gone. */
bool plat_usbser_present(void);
bool plat_usbser_open(int baud);
void plat_usbser_close(void);
int plat_usbser_read(void *buf, size_t n, int timeout_ms);
int plat_usbser_write(const void *buf, size_t n);
uint32_t plat_unix_time(void);                  /* 0 while the clock isn't set */

/* Media: one sound or video file playing at a time (WAV, MP3, Motion-JPEG AVI). UI task.
 * A video shows inside video_parent, fitted to its size (NULL: sound only). */
typedef struct { uint32_t duration_ms, rate; int channels; bool video; int w, h; int fps; } plat_media_info_t;
enum { PM_NONE, PM_PLAYING, PM_PAUSED, PM_ENDED, PM_ERROR };
bool plat_media_open(const char *path, lv_obj_t *video_parent, plat_media_info_t *info, char *err, size_t n);
void plat_media_pause(bool paused);
void plat_media_seek(uint32_t ms);
int plat_media_state(uint32_t *pos_ms);         /* PM_* */
void plat_media_volume(int pct);                /* this file's level under the system volume */
void plat_media_close(void);
bool plat_headphones(void);                     /* plugged into the 3.5 mm jack */
/* Sound recording to a WAV file (16-bit mono), from the built-in microphones. */
bool plat_srec_start(const char *path, int rate, char *err, size_t n);
void plat_srec_stop(void);
bool plat_srec_status(uint32_t *ms, int *peak_dbfs, uint64_t *bytes);   /* false when not recording */
/* Power: the battery (the INA226 gauge), the display sleeping, turning the Tab5 off. */
typedef struct {
    bool ready;                    /* the gauge has a reading */
    int percent;                   /* -1 unknown */
    bool usb, charging, full;
    int minutes_left;              /* on battery; -1 unknown */
    int mv, ma;                    /* pack voltage, current (+ discharging) */
} plat_battery_t;
void plat_battery(plat_battery_t *b);
void plat_display_sleep(bool asleep);           /* backlight and panel off / back on */
bool plat_power_off(void);
/* A JPEG in memory, decoded to RGB565 (malloc'd, w x h pixels, free() it); false if it can't be. */
bool plat_jpeg_decode(const uint8_t *jpg, size_t len, uint16_t **rgb, int *w, int *h);                      /* false: still running (USB is powering it) */
int plat_mic_gain(void);                        /* dB, 0..37 */
void plat_set_mic_gain(int db);
/* One global lock for data shared with background tasks (the time-series store). */
void plat_lock(void);
void plat_unlock(void);
/* Map a device path ("/data/...", "/sd/...") to a real one (identity on the device; a folder
 * under sim/root in the simulator). Returns buf. */
const char *plat_path(const char *vpath, char *buf, size_t n);
void plat_mkdir(const char *real_path);   /* creates parents too; real path from plat_path */
/* Run fn on the UI task later (from any task). */
void plat_ui_async(void (*fn)(void *), void *arg);

/* Threads for the Lua runtime: each app runs on its own thread and reaches LVGL only through
 * plat_ui_sync (never call that from the UI task: use plat_on_ui to tell). Memory comes
 * from PSRAM on the device. */
typedef struct plat_sem plat_sem_t;
bool plat_thread(void (*fn)(void *), void *arg, int stack_kb, const char *name);
void plat_thread_exit(void);                    /* the calling thread ends */
plat_sem_t *plat_sem_new(void);
void plat_sem_free(plat_sem_t *s);
void plat_sem_give(plat_sem_t *s);
bool plat_sem_take(plat_sem_t *s, int timeout_ms);   /* -1 waits forever */
void plat_sleep_ms(int ms);
void plat_ui_sync(void (*fn)(void *), void *arg);
bool plat_on_ui(void);
void *plat_realloc(void *p, size_t n);          /* n == 0 frees */

/* GPIO and the backpack's I2C bus for scripts. Pins are the Tab5's GPIO numbers; only the
 * free header pins are allowed (plat_gpio_allowed). Modes: 0 input, 1 output, 2 input with
 * pull-up, 3 input with pull-down. I2C returns false on a NACK or bus error. */
bool plat_gpio_allowed(int pin);
const char *plat_gpio_pins(void);               /* e.g. "G2 G5 G16 G17 ..." for messages */
bool plat_gpio_mode(int pin, int mode);
bool plat_gpio_write(int pin, bool level);
int plat_gpio_read(int pin);                    /* 0, 1, or -1 when not allowed */
/* The backpack's sensors beyond tsdb. The thermal camera (MLX90640): 32 x 24 temperatures in
 * degrees C, row-major as the sensor sees it; copies the newest picture and the sensor's own
 * temperature, and returns its sequence number (0: no camera, nothing copied). The gas sensor
 * (ENS16x): -1 absent, 0 normal, 1 warming up (minutes), 2 first-hour start-up, 3 invalid. */
#define PLAT_THERMAL_W 32
#define PLAT_THERMAL_H 24
uint32_t plat_thermal_frame(float *px, float *ambient);
/* Updates a second (1, 2, 4, 8, 16, 32; 0 to just ask). Returns the rate asked for; *limited is
 * true when the bus couldn't keep up and the camera fell back to 8. */
int plat_thermal_rate(int hz, bool *limited);
/* Raw keyboard, for games: while a function is set, every press and release goes to it (on the
 * keyboard's own task) instead of the desktop. key: an LVGL key or a character, 0 for a modifier;
 * mod: that modifier's PLAT_MOD_* bit. NULL gives the keyboard back to the desktop. */
#define PLAT_MOD_SHIFT 0x01
#define PLAT_MOD_SYM   0x02
#define PLAT_MOD_CTRL  0x04
#define PLAT_MOD_ALT   0x08
typedef void (*plat_key_fn)(uint32_t key, uint8_t mod, bool down, void *arg);
void plat_raw_keys(plat_key_fn fn, void *arg);
/* A full-screen app has the Tab5 to itself: while on, the sensors stop polling and the recorder
 * stops writing rows (they carry on when it's off again). */
void plat_exclusive(bool on);
/* Sound Meter: keep the sound-level channel (mic.level) measuring for the next few seconds
 * (call it every second or so while showing it). */
void plat_mic_meter(void);
bool plat_exclusive_on(void);
int plat_air_validity(void);
int plat_i2c_scan(uint8_t *found, int max);
bool plat_i2c_write(uint8_t addr, const uint8_t *data, size_t n);
bool plat_i2c_read(uint8_t addr, const uint8_t *wr, size_t wn, uint8_t *rd, size_t rn);

/* Serial ports for scripts: 0 = the M5-Bus UART (TX G37, RX G38), 1 = RS-485 (half duplex).
 * open returns false when the port is busy or the settings are wrong. read waits up to
 * timeout_ms for the first byte and returns how many bytes it got. */
bool plat_uart_open(int port, int baud);
void plat_uart_close(int port);
int plat_uart_write(int port, const void *data, size_t n);
int plat_uart_read(int port, void *buf, size_t n, int timeout_ms);

/* Camera (one user at a time). All calls on the UI task; the slow parts run elsewhere and
 * report back through done(ok, message, arg) on the UI task. open shows the live preview
 * inside parent. Paths are device paths (folders are made as needed). */
typedef void (*plat_cam_done_t)(bool ok, const char *message, void *arg);
void plat_camera_open(lv_obj_t *parent, plat_cam_done_t done, void *arg);
void plat_camera_close(void);
void plat_camera_photo(const char *path, plat_cam_done_t done, void *arg);
void plat_camera_record(const char *path, bool start, plat_cam_done_t done, void *arg);
bool plat_camera_recording(void);
void plat_camera_status(char *buf, size_t n);      /* "30 fps \xc2\xb7 12 s \xc2\xb7 18.2 MB" while recording */
