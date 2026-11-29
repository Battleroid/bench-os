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
    int h = tm.tm_hour % 12;
    snprintf(buf, n, "%d:%02d %s", h ? h : 12, tm.tm_min, tm.tm_hour < 12 ? "AM" : "PM");
}

uint32_t plat_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
void plat_set_brightness(int percent) { t5_display_set_brightness(percent); }
void plat_set_volume(int percent) { sound_set_volume(percent); }

void plat_sound(const char *event)
{
    if (plat_setting_get("sounds", 1)) sound_play(event);
}

static const plat_volume_t VOLS[] = {
    { "/data", "Internal", "internal", false },
    { "/sd", "microSD", "sd", true },
};
int plat_volumes(const plat_volume_t **out) { *out = VOLS; return 2; }

bool plat_volume_space(const char *path, uint64_t *total, uint64_t *free_bytes)
{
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

void plat_restart(void) { esp_restart(); }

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
