// Device platform for the desktop (t5desk/plat.h): NVS settings, clock, volumes,
// brightness, UI-task marshalling, and system sounds.
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include "esp_timer.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "t5_display/t5_display.h"
#include "t5_storage/t5_storage.h"
#include "t5_usb/usb.h"
#include "t5desk/rec.h"
#include "t5_camera/camera.h"
#include "esp_vfs_fat.h"
#include "t5_time/t5_time.h"
#include "esp_system.h"
#include "t5_ui/t5_ui.h"
#include "t5desk/plat.h"
#include "sound.h"

static nvs_handle_t s_nvs;
static bool s_nvs_ok;

static void nvs_open_once(void)
{
    static bool tried;
    if (tried) return;
    tried = true;
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) { nvs_flash_erase(); e = nvs_flash_init(); }
    s_nvs_ok = e == ESP_OK && nvs_open("desk", NVS_READWRITE, &s_nvs) == ESP_OK;
}

int plat_setting_get(const char *key, int def)
{
    nvs_open_once();
    int32_t v;
    return s_nvs_ok && nvs_get_i32(s_nvs, key, &v) == ESP_OK ? (int)v : def;
}

void plat_setting_set(const char *key, int value)
{
    nvs_open_once();
    if (!s_nvs_ok) return;
    nvs_set_i32(s_nvs, key, value);
    nvs_commit(s_nvs);
}

void plat_time_text(char *buf, size_t n)
{
    struct tm tm;
    if (!t5_time_valid() || !t5_time_local(&tm)) { snprintf(buf, n, "--:--"); return; }   /* clock not set yet */
    if (plat_setting_get("h24", 0)) { snprintf(buf, n, "%02d:%02d", tm.tm_hour, tm.tm_min); return; }
    int h = tm.tm_hour % 12;
    snprintf(buf, n, "%d:%02d %s", h ? h : 12, tm.tm_min, tm.tm_hour < 12 ? "AM" : "PM");
}

bool plat_time_local(int *y, int *mo, int *d, int *h, int *mi)
{
    struct tm tm;
    if (!t5_time_valid() || !t5_time_local(&tm)) return false;
    *y = tm.tm_year + 1900; *mo = tm.tm_mon + 1; *d = tm.tm_mday; *h = tm.tm_hour; *mi = tm.tm_min;
    return true;
}
void plat_time_set_local(int y, int mo, int d, int h, int mi)
{
    struct tm tm = { .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d, .tm_hour = h, .tm_min = mi, .tm_isdst = -1 };
    t5_time_set(mktime(&tm), T5_TIME_SRC_USER);
}
int plat_tz_count(void) { return t5_time_zone_count(); }
const char *plat_tz_name(int i) { const char *n, *p; return t5_time_zone(i, &n, &p) ? n : ""; }
int plat_tz_current(void)
{
    const char *cur = t5_time_tz();
    for (int i = 0; i < t5_time_zone_count(); i++) { const char *n, *p; if (t5_time_zone(i, &n, &p) && cur && !strcmp(p, cur)) return i; }
    return -1;
}
void plat_tz_set(int i) { const char *n, *p; if (t5_time_zone(i, &n, &p)) t5_time_set_tz(p); }

uint32_t plat_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
void plat_set_brightness(int percent) { t5_display_set_brightness(percent); }
void plat_set_volume(int percent) { sound_set_volume(percent); }

void plat_sound(const char *event)
{
    /* the volume sample plays even with system sounds off: it's how you hear the new level */
    if (!strcmp(event, "volume") || plat_setting_get("sounds", 1)) sound_play(event);
}

static const plat_volume_t VOLS[] = {
    { "/data", "Internal", "internal", false },
    { "/sd", "microSD", "sd", true },
    { "/usb", "USB drive", "usb", true },        /* listed only while a drive is mounted */
};
int plat_volumes(const plat_volume_t **out) { *out = VOLS; return t5_usb_storage_mounted() ? 3 : 2; }
int plat_volumes_all(const plat_volume_t **out) { *out = VOLS; return 3; }
bool plat_volume_present(const char *path)
{
    if (!strcmp(path, "/usb")) return t5_usb_storage_mounted();
    if (!strcmp(path, "/sd")) return t5_storage_sd_state() == T5_SD_MOUNTED;
    return true;
}
bool plat_disk_mode_start(char *err, size_t n)
{
    if (t5_storage_sd_state() != T5_SD_MOUNTED) { snprintf(err, n, "There's no microSD card in the Tab5."); return false; }
    if (rec_active()) { snprintf(err, n, "The Data Logger is writing to the card. Stop logging first."); return false; }
    t5_err_t e = t5_usbc_set_mode(T5_USBC_STORAGE, 0);
    if (e == T5_OK) return true;
    if (e == T5_ERR_BUSY) snprintf(err, n, "Something is playing or recording sound (Media Player, Sound Recorder or a game). Stop it and try again.");
    else snprintf(err, n, "A file on the card may be open (%s). Close what's using it and try again.", t5_err_str(e));
    return false;
}
void plat_disk_mode_stop(void) { t5_usbc_set_mode(T5_USBC_CONSOLE, 0); }
bool plat_disk_mode(void) { return t5_usbc_mode() == T5_USBC_STORAGE; }

bool plat_volume_eject(const char *path)
{
    if (!strcmp(path, "/usb")) return t5_usb_storage_eject() == T5_OK;
    if (!strcmp(path, "/sd")) return t5_storage_sd_eject() == T5_OK;
    return false;
}

bool plat_volume_space(const char *path, uint64_t *total, uint64_t *free_bytes)
{
    if (!strcmp(path, "/usb")) {
        if (!t5_usb_storage_mounted()) return false;
        uint64_t t = 0, f = 0;
        if (esp_vfs_fat_info("/usb", &t, &f) != ESP_OK) return false;
        *total = t;
        *free_bytes = f;
        return true;
    }
    if (!strcmp(path, "/sd")) {
        t5_sd_info_t i;
        if (t5_storage_sd_info(&i) != T5_OK) return false;
        *total = i.total_bytes;
        *free_bytes = i.free_bytes;
        return true;
    }
    if (!strcmp(path, "/data")) {
        uint64_t t, u;
        if (t5_storage_data_usage(&t, &u) != T5_OK) return false;
        *total = t;
        *free_bytes = t - u;
        return true;
    }
    return false;
}

/* the microSD card, for Card Setup */
void plat_card_info(plat_card_t *c)
{
    memset(c, 0, sizeof *c);
    if (plat_disk_mode()) { c->state = PLAT_CARD_USB; return; }
    t5_sd_state_t st = t5_storage_sd_state();
    c->state = st == T5_SD_MOUNTED ? PLAT_CARD_OK : st == T5_SD_FAILED ? PLAT_CARD_UNREADABLE : st == T5_SD_EJECTED ? PLAT_CARD_EJECTED : PLAT_CARD_NONE;
    t5_sd_info_t i;
    if (c->state != PLAT_CARD_OK || t5_storage_sd_info(&i) != T5_OK) return;
    snprintf(c->product, sizeof c->product, "%.7s", i.name);
    c->total = i.total_bytes;
    c->free = i.free_bytes;
    c->capacity_mb = i.capacity_mb;
    c->khz = i.freq_khz;
    c->bus_width = i.bus_width;
    c->cluster = i.cluster_bytes;
    static const char *const FS[] = { "", "FAT12", "FAT16", "FAT32", "exFAT" };
    snprintf(c->fs, sizeof c->fs, "%s", i.fs_type < 5 ? FS[i.fs_type] : "");
}
extern int elfapp_loaded(void);                     /* elfapp_plat.c */
bool plat_card_format(char *err, size_t n)
{
    plat_web_status_t ws;
    plat_web_status(&ws);
    plat_map_status_t ms;
    plat_maps_status(&ms);
    plat_card_t c;
    plat_card_info(&c);
    if (c.state == PLAT_CARD_USB) { snprintf(err, n, "The card is shared over USB-C (USB disk mode). Stop sharing it first."); return false; }
    if (c.state == PLAT_CARD_NONE || c.state == PLAT_CARD_EJECTED) { snprintf(err, n, "There's no microSD card in the Tab5."); return false; }
    if (rec_active()) { snprintf(err, n, "The Data Logger is writing to the card. Stop logging first."); return false; }
    if (elfapp_loaded()) { snprintf(err, n, "A native app from the card is open. Quit it first."); return false; }
    if (ws.running) { snprintf(err, n, "Web Sharing is sharing the card. Stop it first."); return false; }
    if (ms.running) { snprintf(err, n, "Maps are downloading to the card. Cancel the download first."); return false; }
    t5_err_t e = t5_storage_sd_format();
    if (e != T5_OK) { snprintf(err, n, "The card couldn't be initialized (%s). Try another card, or check it in a computer.", t5_err_str(e)); return false; }
    return true;
}

void plat_restart(void) { esp_restart(); }

#include "t5_battery/battery.h"
#include "t5_power/power.h"
void plat_battery(plat_battery_t *b)
{
    t5_battery_status_t s;
    t5_battery_status(&s);
    memset(b, 0, sizeof *b);
    b->ready = s.ready;
    b->percent = s.percent;
    b->usb = s.usb;
    b->charging = s.charge == T5_CHG_CHARGING;
    b->full = s.charge == T5_CHG_FULL;
    b->minutes_left = s.minutes_left;
    b->mv = s.mv;
    b->ma = s.ma10 / 10;
}
void plat_display_sleep(bool asleep)
{
    t5_display_blank(asleep);
    if (!asleep) t5_display_set_brightness(plat_setting_get("bright", 80));
}
bool plat_jpeg_decode(const uint8_t *jpg, size_t len, uint16_t **rgb, int *w, int *h)
{
    uint16_t aw, ah, rw, rh;                          /* the decoder writes whole 16-pixel blocks */
    if (t5_jpeg_size(jpg, len, &aw, &ah) != T5_OK || t5_jpeg_dims(jpg, len, &rw, &rh) != T5_OK) return false;
    if ((uint32_t)aw * ah > 3000u * 2000u) return false;
    /* straight into our buffer: t5_jpeg_decode would make its own copy of both the file and the
     * picture, twice the PSRAM, which a phone photo (8 MB as RGB565) doesn't leave */
    size_t bytes = ((size_t)aw * ah * 2 + 127) & ~(size_t)127;
    uint16_t *full = t5_jpeg_alloc(bytes);
    uint8_t *in = t5_jpeg_alloc(len);
    if (!full || !in) { free(full); free(in); return false; }
    memcpy(in, jpg, len);
    uint16_t ow, oh;
    t5_err_t e = t5_jpeg_decode_dma(in, len, full, bytes, &ow, &oh);
    free(in);
    if (e != T5_OK) { free(full); return false; }
    if (aw != rw) for (int y = 0; y < rh; y++) memmove(full + (size_t)y * rw, full + (size_t)y * aw, (size_t)rw * 2);   /* drop the padding */
    *rgb = full; *w = rw; *h = rh;
    return true;
}
bool plat_power_off(void) { return t5_power_soft_off(T5_OFF_USER, false) == T5_OK; }

#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "t5_wifi/wifi.h"
#include "t5_bsp/xpin.h"
void plat_wifi_status(plat_wifi_status_t *s)
{
    t5_wifi_status_t w;
    t5_wifi_status(&w);
    memset(s, 0, sizeof *s);
    s->state = (int)w.state;                     /* PW_* follow t5_wifi_state_t */
    s->enabled = w.enabled;
    s->time_synced = w.time_synced;
    snprintf(s->ssid, sizeof s->ssid, "%s", w.ssid);
    if (w.state == T5_WIFI_CONNECTED) snprintf(s->ip, sizeof s->ip, "%u.%u.%u.%u", w.ip[0], w.ip[1], w.ip[2], w.ip[3]);
    snprintf(s->error, sizeof s->error, "%s", w.last_error);
    snprintf(s->c6, sizeof s->c6, "%s", w.c6_version);
    s->rssi = w.rssi;
}
void plat_hotspot(bool on) { t5_wifi_hotspot(on); }
void plat_hotspot_status(plat_hotspot_t *s)
{
    t5_wifi_hotspot_t h;
    t5_wifi_hotspot_status(&h);
    memset(s, 0, sizeof *s);
    s->on = h.on;
    s->up = h.up;
    s->clients = h.clients;
    snprintf(s->ssid, sizeof s->ssid, "%s", h.ssid);
    snprintf(s->pass, sizeof s->pass, "%s", h.pass);
    if (h.up) snprintf(s->ip, sizeof s->ip, "%u.%u.%u.%u", h.ip[0], h.ip[1], h.ip[2], h.ip[3]);
    memset(h.pass, 0, sizeof h.pass);
}
void plat_wifi_enable(bool on) { t5_wifi_enable(on); }
void plat_wifi_scan(void) { t5_wifi_scan(); }
bool plat_wifi_scanning(void) { return t5_wifi_scanning(); }
int plat_wifi_results(plat_wifi_ap_t *out, int max)
{
    t5_wifi_ap_t ap[T5_WIFI_MAX_SCAN];
    int n = t5_wifi_scan_results(ap, max < T5_WIFI_MAX_SCAN ? max : T5_WIFI_MAX_SCAN);
    for (int i = 0; i < n; i++) {
        memcpy(out[i].ssid, ap[i].ssid, sizeof out[i].ssid - 1);
        out[i].ssid[sizeof out[i].ssid - 1] = 0;
        out[i].rssi = ap[i].rssi;
        out[i].secured = ap[i].secured;
        out[i].saved = ap[i].saved;
    }
    return n;
}
void plat_wifi_join(const char *ssid, const char *pass, bool remember) { t5_wifi_connect(ssid, pass, remember); }
void plat_wifi_leave(void) { t5_wifi_disconnect(); }
void plat_wifi_forget(const char *ssid) { t5_wifi_forget(ssid); }
void plat_wifi_antenna(bool external) { t5_xpin_output(T5_XP_RF_ANT_SEL, external); }   /* RF_PTH_L_INT_H_EXT: high is the external connector */

static t5_usb_serial_t *s_usbser;
bool plat_usbser_present(void) { return t5_usb_serial_present(); }
bool plat_usbser_open(int baud)
{
    if (s_usbser) return true;
    return t5_usb_serial_open((uint32_t)baud, &s_usbser) == T5_OK;
}
void plat_usbser_close(void) { if (s_usbser) { t5_usb_serial_close(s_usbser); s_usbser = NULL; } }
int plat_usbser_read(void *buf, size_t n, int timeout_ms)
{
    if (!s_usbser) return -1;
    int r = t5_usb_serial_read(s_usbser, buf, n, (uint32_t)timeout_ms);
    return r < 0 ? -1 : r;
}
int plat_usbser_write(const void *buf, size_t n)
{
    if (!s_usbser) return -1;
    int r = t5_usb_serial_write(s_usbser, buf, n, 500);
    return r < 0 ? -1 : r;
}
uint32_t plat_unix_time(void) { return t5_time_valid() ? (uint32_t)time(NULL) : 0; }

void plat_usage(plat_usage_t *u)
{
    memset(u, 0, sizeof *u);
    u->int_total = heap_caps_get_total_size(MALLOC_CAP_INTERNAL);
    u->int_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    u->int_largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    u->ps_total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
    u->ps_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    u->ps_largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
    u->uptime_s = (uint32_t)(esp_timer_get_time() / 1000000);
    /* busy = 1 - (idle task's run time / wall time) since the last call, per core. The run-time
     * counter is 32-bit microseconds (wraps every ~71 minutes): subtract in that type. */
    static configRUN_TIME_COUNTER_TYPE last_idle[2];
    static uint32_t last_t;
    static int last_cpu[2];
    static bool primed;
    uint32_t now = (uint32_t)esp_timer_get_time();
    uint32_t dt = now - last_t;
    u->ncpu = 2;
    if (!primed || dt > 100000) {
        for (int c = 0; c < 2; c++) {
            configRUN_TIME_COUNTER_TYPE idle = ulTaskGetIdleRunTimeCounterForCore(c);
            if (primed) last_cpu[c] = LV_CLAMP(0, 100 - (int)((uint64_t)(configRUN_TIME_COUNTER_TYPE)(idle - last_idle[c]) * 100 / dt), 100);
            last_idle[c] = idle;
        }
        last_t = now;
        primed = true;
    }
    for (int c = 0; c < 2; c++) u->cpu[c] = last_cpu[c];
    static char chip[48];
    if (!chip[0]) {
        esp_chip_info_t ci;
        esp_chip_info(&ci);
        snprintf(chip, sizeof chip, "ESP32-P4 rev %d.%d, %d MHz", ci.revision / 100, ci.revision % 100, CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ);
    }
    u->chip = chip;
}

void plat_ui_async(void (*fn)(void *), void *arg) { t5_ui_async(fn, arg); }

/* ---- lock and paths ---- */
#include <errno.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
static SemaphoreHandle_t s_lock;
void plat_lock(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateRecursiveMutex();
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
}
void plat_unlock(void) { xSemaphoreGiveRecursive(s_lock); }
const char *plat_path(const char *v, char *buf, size_t n) { snprintf(buf, n, "%s", v); return buf; }
void plat_mkdir(const char *p)
{
    char b[160];
    snprintf(b, sizeof b, "%s", p);
    for (char *c = b + 1; *c; c++) if (*c == '/') { *c = 0; mkdir(b, 0775); *c = '/'; }
    mkdir(b, 0775);
}

/* a full-screen app has the Tab5 (sensors.c, air.c, thermal.c and the recorder look) */
static volatile bool s_exclusive;
void plat_exclusive(bool on) { s_exclusive = on; }
bool plat_exclusive_on(void) { return s_exclusive; }
