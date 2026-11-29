// Simulator platform: settings in memory, fixed clock, a pretend SD card, sounds logged.
#include <stdio.h>
#include <string.h>
#include "lvgl.h"
#include "t5desk/plat.h"

uint32_t sim_ms(void);

static struct { char k[16]; int v; } s_set[32];
static int s_nset;

void plat_sound(const char *ev) { (void)ev; }
int plat_setting_get(const char *key, int def)
{
    for (int i = 0; i < s_nset; i++) if (!strcmp(s_set[i].k, key)) return s_set[i].v;
    return def;
}
void plat_setting_set(const char *key, int v)
{
    for (int i = 0; i < s_nset; i++) if (!strcmp(s_set[i].k, key)) { s_set[i].v = v; return; }
    if (s_nset < 32) { snprintf(s_set[s_nset].k, 16, "%s", key); s_set[s_nset++].v = v; }
}
void plat_time_text(char *b, size_t n) { snprintf(b, n, "9:54 PM"); }
uint32_t plat_ms(void) { return sim_ms(); }
void plat_set_brightness(int p) { (void)p; }
void plat_set_volume(int p) { (void)p; }
static const plat_volume_t VOLS[] = { { "/data", "Internal", "internal", false }, { "/sd", "microSD", "sd", true } };
int plat_volumes(const plat_volume_t **out) { *out = VOLS; return 2; }
bool plat_volume_space(const char *path, uint64_t *t, uint64_t *f)
{
    if (!strcmp(path, "/sd")) { *t = 31914983424ull; *f = 30436000000ull; return true; }
    if (!strcmp(path, "/data")) { *t = 3604480; *f = 3500000; return true; }
    return false;
}
void plat_restart(void) { printf("RESTART requested\n"); }
void plat_ui_async(void (*fn)(void *), void *arg) { lv_async_call(fn, arg); }

/* ---- simulator-only: locks, paths, fake sensors ---- */
#include <math.h>
#include <stdlib.h>
#include <sys/stat.h>
#include "t5desk/tsdb.h"
void plat_lock(void) {}
void plat_unlock(void) {}
const char *plat_path(const char *v, char *buf, size_t n) { snprintf(buf, n, "sim/root%s", v); return buf; }
void plat_mkdir(const char *p)
{
    char b[256];
    snprintf(b, sizeof b, "%s", p);
    for (char *c = b + 1; *c; c++) if (*c == '/') { *c = 0; mkdir(b, 0775); *c = '/'; }
    mkdir(b, 0775);
}
static int s_ch_t, s_ch_p, s_ch_c, s_ch_a;
static void sim_sense(lv_timer_t *t)
{
    (void)t;
    float s = sim_ms() / 1000.f;
    tsdb_push(s_ch_t, sim_ms(), 27.3f + 0.9f * sinf(s / 40) + 0.05f * sinf(s * 3.1f));
    tsdb_push(s_ch_p, sim_ms(), 1019.25f + 0.35f * cosf(s / 60) + 0.02f * sinf(s * 1.7f));
    tsdb_push(s_ch_a, sim_ms(), 0.6f * sinf(s * 2.1f) + 0.12f * sinf(s * 9.3f));
    tsdb_push(s_ch_c, sim_ms(), 44.f + 1.5f * sinf(s / 25));
}
void sim_sensors_start(void)
{
    s_ch_t = tsdb_channel("bmp390.temp", "Temperature", "\xc2\xb0""C", "BMP390 @ 0x77", 2);
    s_ch_p = tsdb_channel("bmp390.press", "Pressure", "hPa", "BMP390 @ 0x77", 2);
    s_ch_a = tsdb_channel("imu.ax", "Accel X", "g", "BMI270", 3);
    s_ch_c = tsdb_channel("tab5.chip", "Chip temp", "\xc2\xb0""C", "ESP32-P4", 1);
    lv_timer_create(sim_sense, 100, NULL);
}
