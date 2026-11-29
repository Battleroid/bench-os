#pragma once
/* What the desktop needs from the platform. Implemented by firmware/main/plat_esp.c on the
 * device and sim/plat_sim.c in the PC simulator. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "lvgl.h"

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
bool plat_volume_space(const char *path, uint64_t *total, uint64_t *free_bytes);
void plat_restart(void);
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
