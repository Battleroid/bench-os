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
