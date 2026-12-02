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
static int s_h = 21, s_mi = 54, s_tz = 0;
void plat_time_text(char *b, size_t n)
{
    if (plat_setting_get("h24", 0)) snprintf(b, n, "%02d:%02d", s_h, s_mi);
    else snprintf(b, n, "%d:%02d %s", s_h % 12 ? s_h % 12 : 12, s_mi, s_h < 12 ? "AM" : "PM");
}
bool plat_time_local(int *y, int *mo, int *d, int *h, int *mi) { *y = 2026; *mo = 11; *d = 29; *h = s_h; *mi = s_mi; return true; }
void plat_time_set_local(int y, int mo, int d, int h, int mi) { (void)y; (void)mo; (void)d; s_h = h; s_mi = mi; }
static const char *const TZ[] = { "Eastern (New York)", "Central (Chicago)", "Mountain (Denver)", "Pacific (Los Angeles)", "UTC" };
int plat_tz_count(void) { return 5; }
const char *plat_tz_name(int i) { return i >= 0 && i < 5 ? TZ[i] : ""; }
int plat_tz_current(void) { return s_tz; }
void plat_tz_set(int i) { s_tz = i; }
uint32_t plat_ms(void) { return sim_ms(); }
void plat_set_brightness(int p) { (void)p; }
void plat_set_volume(int p) { (void)p; }
static const plat_volume_t VOLS[] = { { "/data", "Internal", "internal", false }, { "/sd", "microSD", "sd", true } };
int plat_volumes(const plat_volume_t **out) { *out = VOLS; return 2; }
int plat_volumes_all(const plat_volume_t **out) { *out = VOLS; return 2; }
bool plat_volume_present(const char *p) { (void)p; return true; }
bool plat_volume_eject(const char *p) { printf("EJECT %s\n", p); return true; }
bool plat_volume_space(const char *path, uint64_t *t, uint64_t *f)
{
    if (!strcmp(path, "/sd")) { *t = 31914983424ull; *f = 30436000000ull; return true; }
    if (!strcmp(path, "/data")) { *t = 3604480; *f = 3500000; return true; }
    return false;
}
/* ---- threads for Lua: pthreads; plat_ui_sync queues the call for the main loop ---------- */
#include <pthread.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
struct plat_sem { pthread_mutex_t m; pthread_cond_t c; int n; };
typedef struct { void (*fn)(void *); void *arg; } th_t;
static void *th_main(void *p) { th_t t = *(th_t *)p; free(p); t.fn(t.arg); return NULL; }
bool plat_thread(void (*fn)(void *), void *arg, int stack_kb, const char *name)
{
    (void)name;
    th_t *t = malloc(sizeof *t);
    t->fn = fn; t->arg = arg;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, (size_t)stack_kb * 1024 * 4);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_t id;
    bool ok = pthread_create(&id, &a, th_main, t) == 0;
    pthread_attr_destroy(&a);
    return ok;
}
void plat_thread_exit(void) { pthread_exit(NULL); }
plat_sem_t *plat_sem_new(void)
{
    plat_sem_t *s = calloc(1, sizeof *s);
    pthread_mutex_init(&s->m, NULL);
    pthread_cond_init(&s->c, NULL);
    return s;
}
void plat_sem_free(plat_sem_t *s) { if (!s) return; pthread_mutex_destroy(&s->m); pthread_cond_destroy(&s->c); free(s); }
void plat_sem_give(plat_sem_t *s) { pthread_mutex_lock(&s->m); s->n++; pthread_cond_signal(&s->c); pthread_mutex_unlock(&s->m); }
bool plat_sem_take(plat_sem_t *s, int ms)
{
    /* timeouts count simulated milliseconds, which run faster than real ones */
    uint32_t end = sim_ms() + (uint32_t)(ms < 0 ? 0 : ms);
    pthread_mutex_lock(&s->m);
    while (!s->n) {
        if (ms >= 0 && (int32_t)(sim_ms() - end) >= 0) { pthread_mutex_unlock(&s->m); return false; }
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 1000000;
        if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
        pthread_cond_timedwait(&s->c, &s->m, &ts);
    }
    s->n--;
    pthread_mutex_unlock(&s->m);
    return true;
}
void plat_sleep_ms(int ms) { uint32_t end = sim_ms() + (uint32_t)(ms > 0 ? ms : 1); while ((int32_t)(sim_ms() - end) < 0) usleep(200); }
static pthread_t s_ui_thread;
static bool s_ui_known;
bool plat_on_ui(void) { return !s_ui_known || pthread_equal(pthread_self(), s_ui_thread); }
typedef struct { void (*fn)(void *); void *arg; volatile int done; } uicall_t;
static uicall_t *s_calls[16];
static int s_ncalls;
static pthread_mutex_t s_call_m = PTHREAD_MUTEX_INITIALIZER;
void plat_ui_sync(void (*fn)(void *), void *arg)
{
    if (plat_on_ui()) { fn(arg); return; }
    uicall_t c = { fn, arg, 0 };
    for (;;) {
        pthread_mutex_lock(&s_call_m);
        if (s_ncalls < 16) { s_calls[s_ncalls++] = &c; pthread_mutex_unlock(&s_call_m); break; }
        pthread_mutex_unlock(&s_call_m);
        usleep(500);
    }
    while (!c.done) usleep(100);
}
/* fire-and-forget calls, kept in order with the waiting ones */
typedef struct { void (*fn)(void *); void *arg; } post_t;
static post_t s_posts[256];
static int s_nposts;
void sim_ui_post(void (*fn)(void *), void *arg)
{
    pthread_mutex_lock(&s_call_m);
    if (s_nposts < 256) s_posts[s_nposts++] = (post_t){ fn, arg };
    pthread_mutex_unlock(&s_call_m);
}
/* called by the simulator's main loop on every tick */
void sim_ui_pump(void)
{
    if (!s_ui_known) { s_ui_thread = pthread_self(); s_ui_known = true; }
    for (;;) {
        pthread_mutex_lock(&s_call_m);
        post_t p = { 0 };
        if (s_nposts) { p = s_posts[0]; memmove(s_posts, s_posts + 1, sizeof s_posts[0] * (s_nposts - 1)); s_nposts--; }
        pthread_mutex_unlock(&s_call_m);
        if (!p.fn) break;
        p.fn(p.arg);
    }
    for (;;) {
        pthread_mutex_lock(&s_call_m);
        uicall_t *c = s_ncalls ? s_calls[0] : NULL;
        if (c) { memmove(s_calls, s_calls + 1, sizeof s_calls[0] * (s_ncalls - 1)); s_ncalls--; }
        pthread_mutex_unlock(&s_call_m);
        if (!c) break;
        c->fn(c->arg);
        c->done = 1;
    }
}
void *plat_realloc(void *p, size_t n) { if (!n) { free(p); return NULL; } return realloc(p, n); }
/* GPIO and I2C: a pretend pin bank and a bus with one BMP390 at 0x77 */
static int s_pins[64];
bool plat_gpio_allowed(int pin) { static const int P[] = { 2, 16, 17, 45, 47, 48, 51, 52 }; for (int i = 0; i < 8; i++) if (P[i] == pin) return true; return false; }
const char *plat_gpio_pins(void) { return "G2 G16 G17 G45 G47 G48 G51 G52"; }
bool plat_gpio_mode(int pin, int mode) { (void)mode; return plat_gpio_allowed(pin); }
bool plat_gpio_write(int pin, bool level) { if (!plat_gpio_allowed(pin)) return false; s_pins[pin] = level; printf("GPIO %d = %d\n", pin, level); return true; }
int plat_gpio_read(int pin) { return plat_gpio_allowed(pin) ? s_pins[pin] : -1; }
int plat_i2c_scan(uint8_t *found, int max) { if (max > 0) found[0] = 0x77; return max > 0; }
bool plat_i2c_write(uint8_t addr, const uint8_t *d, size_t n) { (void)d; (void)n; return addr == 0x77 || addr == 0x48 || addr == 0x44; }
bool plat_i2c_read(uint8_t addr, const uint8_t *wr, size_t wn, uint8_t *rd, size_t rn)
{
    if (addr == 0x44) {                      /* an SHT4x: 22.5 °C, 45 % (CRC bytes not checked) */
        static const uint8_t m[6] = { 0x62, 0xBE, 0, 0x68, 0x72, 0 };
        for (size_t i = 0; i < rn; i++) rd[i] = i < 6 ? m[i] : 0;
        return true;
    }
    if (addr == 0x48) {                      /* a TMP117-like chip: register 0 reads 0x0C80 (25.0 °C) */
        for (size_t i = 0; i < rn; i++) rd[i] = i == 0 ? 0x0C : i == 1 ? 0x80 : 0;
        return true;
    }
    if (addr != 0x77) return false;
    for (size_t i = 0; i < rn; i++) rd[i] = (wn && wr[0] == 0x00 && i == 0) ? 0x60 : 0;   /* chip id */
    return true;
}

/* serial ports: a loopback (what's written can be read back) */
static uint8_t s_ub[2][1024];
static int s_ulen[2];
static bool s_uopen[2];
bool plat_uart_open(int port, int baud) { if (port < 0 || port > 1 || s_uopen[port] || baud < 300) return false; s_uopen[port] = true; s_ulen[port] = 0; return true; }
void plat_uart_close(int port) { if (port >= 0 && port <= 1) s_uopen[port] = false; }
int plat_uart_write(int port, const void *d, size_t n)
{
    if (port < 0 || port > 1 || !s_uopen[port]) return -1;
    size_t room = sizeof s_ub[0] - (size_t)s_ulen[port];
    if (n > room) n = room;
    memcpy(s_ub[port] + s_ulen[port], d, n);
    s_ulen[port] += (int)n;
    return (int)n;
}
int plat_uart_read(int port, void *buf, size_t n, int timeout_ms)
{
    (void)timeout_ms;
    if (port < 0 || port > 1 || !s_uopen[port]) return -1;
    int k = (int)n < s_ulen[port] ? (int)n : s_ulen[port];
    memcpy(buf, s_ub[port], (size_t)k);
    memmove(s_ub[port], s_ub[port] + k, (size_t)(s_ulen[port] - k));
    s_ulen[port] -= k;
    return k;
}

/* camera: a test card for the preview; pictures and movies are small placeholder files */
static bool s_cam_rec;
void plat_camera_open(lv_obj_t *parent, plat_cam_done_t done, void *arg)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, "camera preview (device only)");
    lv_obj_set_style_text_color(l, lv_color_hex(0x9a9aff), 0);
    lv_obj_center(l);
    if (done) done(true, "", arg);
}
void plat_camera_close(void) { s_cam_rec = false; }
static void sim_write(const char *dev, const char *what)
{
    char real[200];
    plat_path(dev, real, sizeof real);
    char dir[200];
    snprintf(dir, sizeof dir, "%s", real);
    char *s = strrchr(dir, '/');
    if (s) { *s = 0; plat_mkdir(dir); }
    FILE *f = fopen(real, "w");
    if (f) { fputs(what, f); fclose(f); }
}
void plat_camera_photo(const char *path, plat_cam_done_t done, void *arg) { sim_write(path, "jpeg"); if (done) done(true, "", arg); }
void plat_camera_record(const char *path, bool start, plat_cam_done_t done, void *arg)
{
    if (start) sim_write(path, "avi");
    s_cam_rec = start;
    if (done) done(true, "", arg);
}
bool plat_camera_recording(void) { return s_cam_rec; }
void plat_camera_status(char *b, size_t n) { snprintf(b, n, s_cam_rec ? "30 fps \xc2\xb7 3 s \xc2\xb7 2.1 MB" : "30 fps \xc2\xb7 SC202CS"); }

void plat_restart(void) { printf("RESTART requested\n"); }
uint32_t plat_unix_time(void) { return (uint32_t)time(NULL); }
void plat_battery(plat_battery_t *b)          /* a pack at 78% on battery, about 5 h left */
{
    memset(b, 0, sizeof *b);
    b->ready = true; b->percent = 78; b->minutes_left = 320; b->mv = 7720; b->ma = 410;
}
void plat_display_sleep(bool asleep) { printf("DISPLAY %s\n", asleep ? "asleep" : "awake"); }
bool plat_jpeg_decode(const uint8_t *jpg, size_t len, uint16_t **rgb, int *w, int *h) { (void)jpg; (void)len; (void)rgb; (void)w; (void)h; return false; }   /* no JPEG decoder here */
bool plat_power_off(void) { printf("POWER off requested\n"); return false; }
void plat_usage(plat_usage_t *u)      /* steady made-up numbers shaped like the device's */
{
    memset(u, 0, sizeof *u);
    u->int_total = 452 * 1024; u->int_free = 190 * 1024; u->int_largest = 96 * 1024;
    u->ps_total = 32 * 1024 * 1024 - 1536 * 1024; u->ps_free = 23 * 1024 * 1024 + 700 * 1024; u->ps_largest = 22 * 1024 * 1024;
    u->ncpu = 2; u->cpu[0] = 23; u->cpu[1] = 8;
    u->uptime_s = sim_ms() / 1000;
    u->chip = "ESP32-P4 rev 1.3, 360 MHz";
}

/* Wi-Fi: three made-up networks. "Bench Lab" takes the test password "bench-test"; joins take
 * about a second of sim time, a scan about two. */
static const plat_wifi_ap_t SIM_APS[] = {
    { "Bench Lab", -42, true, false }, { "Workshop Guest", -61, false, false }, { "Neighbors 5G", -83, true, false },
};
static struct {
    bool on, scanned, saved_lab;
    int state;
    uint32_t scan_done, join_done;
    char ssid[33], error[64];
    bool join_ok, remember;
} W = { .on = true, .state = PW_IDLE };
static void wifi_step(void)
{
    uint32_t now = sim_ms();
    if (W.scan_done && now >= W.scan_done) { W.scan_done = 0; W.scanned = true; }
    if (W.join_done && now >= W.join_done) {
        W.join_done = 0;
        if (W.join_ok) { W.state = PW_CONNECTED; W.error[0] = 0; if (W.remember && !strcmp(W.ssid, "Bench Lab")) W.saved_lab = true; }
        else { W.state = PW_IDLE; snprintf(W.error, sizeof W.error, "Wrong password"); }
    }
}
void plat_wifi_status(plat_wifi_status_t *s)
{
    wifi_step();
    memset(s, 0, sizeof *s);
    s->state = W.on ? W.state : PW_OFF;
    s->enabled = W.on;
    snprintf(s->ssid, sizeof s->ssid, "%s", W.state == PW_CONNECTED || W.state == PW_CONNECTING ? W.ssid : "");
    if (W.state == PW_CONNECTED) { snprintf(s->ip, sizeof s->ip, "192.168.4.27"); s->rssi = -42; s->time_synced = true; }
    snprintf(s->error, sizeof s->error, "%s", W.error);
    snprintf(s->c6, sizeof s->c6, "1.4.1");
}
void plat_wifi_antenna(bool external) { (void)external; }
void plat_wifi_enable(bool on) { W.on = on; if (!on) { W.state = PW_IDLE; W.scanned = false; } }
void plat_wifi_scan(void) { if (W.on) W.scan_done = sim_ms() + 2000; }
bool plat_wifi_scanning(void) { wifi_step(); return W.scan_done != 0; }
int plat_wifi_results(plat_wifi_ap_t *out, int max)
{
    wifi_step();
    if (!W.scanned || !W.on) return 0;
    int n = 0;
    for (size_t i = 0; i < sizeof SIM_APS / sizeof SIM_APS[0] && n < max; i++) {
        out[n] = SIM_APS[i];
        out[n].saved = i == 0 && W.saved_lab;
        n++;
    }
    return n;
}
void plat_wifi_join(const char *ssid, const char *pass, bool remember)
{
    snprintf(W.ssid, sizeof W.ssid, "%s", ssid);
    W.state = PW_CONNECTING;
    W.error[0] = 0;
    W.remember = remember;
    if (!strcmp(ssid, "Bench Lab")) W.join_ok = pass ? !strcmp(pass, "bench-test") : W.saved_lab;
    else W.join_ok = !strcmp(ssid, "Workshop Guest");
    W.join_done = sim_ms() + 1000;
}
void plat_wifi_leave(void) { W.state = PW_IDLE; W.join_done = 0; }
void plat_wifi_forget(const char *ssid) { if (!strcmp(ssid, "Bench Lab")) W.saved_lab = false; if (!strcmp(ssid, W.ssid)) W.state = PW_IDLE; }
void sim_ui_post(void (*fn)(void *), void *arg);
void plat_ui_async(void (*fn)(void *), void *arg) { sim_ui_post(fn, arg); }   /* FIFO, from any thread */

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
static int s_ch_co2 = -1, s_ch_st = -1, s_ch_rh = -1, s_ch_aqi = -1, s_ch_tvoc = -1, s_ch_eco2 = -1;
static int s_ch_tmax = -1, s_ch_tmin = -1, s_ch_tmid = -1;
static void sim_air(lv_timer_t *t)
{
    (void)t;
    float s = sim_ms() / 1000.f;
    float co2 = 820 + 260 * sinf(s / 90) + 12 * sinf(s * 0.7f);
    tsdb_push(s_ch_co2, sim_ms(), co2);
    tsdb_push(s_ch_st, sim_ms(), 25.4f + 0.4f * sinf(s / 70));
    tsdb_push(s_ch_rh, sim_ms(), 43 + 2 * cosf(s / 50));
    float tvoc = 140 + 90 * sinf(s / 60);
    tsdb_push(s_ch_aqi, sim_ms(), tvoc < 65 ? 1 : tvoc < 220 ? 2 : 3);
    tsdb_push(s_ch_tvoc, sim_ms(), tvoc);
    tsdb_push(s_ch_eco2, sim_ms(), 400 + tvoc * 2.2f);
}
/* thermal camera: a room at 23 degrees, a warm mug drifting across it and a hand at one side */
static float s_th[768];
static uint32_t s_th_seq;
static void sim_thermal(lv_timer_t *t)
{
    (void)t;
    float s = sim_ms() / 1000.f, mx = 0, mn = 1e9f;
    float bx = 16 + 9 * sinf(s / 6), by = 13 + 3 * cosf(s / 4);
    for (int y = 0; y < 24; y++)
        for (int x = 0; x < 32; x++) {
            float d1 = (x - bx) * (x - bx) + (y - by) * (y - by), d2 = (x - 4) * (x - 4) * 0.5f + (y - 20) * (y - 20) * 0.15f;
            float v = 22.6f + 0.02f * y + 0.15f * sinf(x * 1.3f + y * 2.1f + s)
                      + 38 * expf(-d1 / 7) + 10.5f * expf(-d2 / 6);
            s_th[y * 32 + x] = v;
            if (v > mx) mx = v;
            if (v < mn) mn = v;
        }
    s_th_seq++;
    tsdb_push(s_ch_tmax, sim_ms(), mx);
    tsdb_push(s_ch_tmin, sim_ms(), mn);
    tsdb_push(s_ch_tmid, sim_ms(), (s_th[11 * 32 + 15] + s_th[11 * 32 + 16] + s_th[12 * 32 + 15] + s_th[12 * 32 + 16]) / 4);
}
uint32_t plat_thermal_frame(float *px, float *ambient)
{
    if (!s_th_seq) return 0;
    if (px) memcpy(px, s_th, sizeof s_th);
    if (ambient) *ambient = 27.9f;
    return s_th_seq;
}
int plat_air_validity(void) { return 0; }
void plat_raw_keys(plat_key_fn fn, void *arg) { (void)fn; (void)arg; }   /* the sim has no hardware keyboard */
static bool s_exclusive;
void plat_exclusive(bool on) { s_exclusive = on; }
bool plat_exclusive_on(void) { return s_exclusive; }
static int s_th_hz = 4;
static lv_timer_t *s_th_timer;
int plat_thermal_rate(int hz, bool *limited)
{
    if (hz > 0) {
        static const int OK[] = { 1, 2, 4, 8, 16, 32 };
        int pick = 4;
        for (int i = 0; i < 6; i++) if (OK[i] <= hz) pick = OK[i];
        s_th_hz = pick;
        if (s_th_timer) lv_timer_set_period(s_th_timer, (uint32_t)(1000 / s_th_hz));
    }
    if (limited) *limited = false;
    return s_th_hz;
}
static int s_ob[12];
static void sim_onboard(lv_timer_t *t)
{
    (void)t;
    float s = sim_ms() / 1000.f, ay = 0.05f * sinf(s / 3), az = -0.99f + 0.01f * sinf(s * 2), ax = 0.6f * sinf(s * 2.1f) * 0.1f;
    float v[12] = { ay, az, 3 * sinf(s * 1.3f), 1.5f * cosf(s), 0.4f * sinf(s * 3), atan2f(ax, sqrtf(ay * ay + az * az)) * 57.3f,
                    atan2f(ay, -az) * 57.3f, 34.8f + 0.3f * sinf(s / 50), 78, 7.98f + 0.01f * sinf(s / 9), 310 + 25 * sinf(s / 4),
                    -48 + 9 * sinf(s * 0.9f) + 4 * sinf(s * 3.7f) };
    for (int i = 0; i < 12; i++) if (i < 8 || i == 11 || ((int)(sim_ms() / 100) % 10) == 0) tsdb_push(s_ob[i], sim_ms(), v[i]);
}
void plat_mic_meter(void) {}
void sim_sensors_start(void)
{
    s_ch_t = tsdb_channel("bmp390.temp", "Temperature", "\xc2\xb0""C", "BMP390 @ 0x77", 2);
    s_ch_p = tsdb_channel("bmp390.press", "Pressure", "hPa", "BMP390 @ 0x77", 2);
    s_ch_a = tsdb_channel("imu.ax", "Accel X", "g", "BMI270", 3);
    s_ch_c = tsdb_channel("tab5.chip", "Chip temp", "\xc2\xb0""C", "ESP32-P4", 1);
    /* the air sensors and thermal camera, after the first four so older scripts' channels stay put */
    s_ch_co2 = tsdb_channel("scd30.co2", "CO2", "ppm", "SCD30 @ 0x61", 0);
    s_ch_st = tsdb_channel("scd30.temp", "Air temp", "\xc2\xb0""C", "SCD30 @ 0x61", 1);
    s_ch_rh = tsdb_channel("scd30.rh", "Humidity", "%", "SCD30 @ 0x61", 1);
    s_ch_aqi = tsdb_channel("ens161.aqi", "Air quality", "AQI", "ENS161 @ 0x53", 0);
    s_ch_tvoc = tsdb_channel("ens161.tvoc", "TVOC", "ppb", "ENS161 @ 0x53", 0);
    s_ch_eco2 = tsdb_channel("ens161.eco2", "eCO2", "ppm", "ENS161 @ 0x53", 0);
    s_ch_tmax = tsdb_channel("mlx90640.max", "Hottest spot", "\xc2\xb0""C", "MLX90640 @ 0x33", 1);
    s_ch_tmin = tsdb_channel("mlx90640.min", "Coldest spot", "\xc2\xb0""C", "MLX90640 @ 0x33", 1);
    s_ch_tmid = tsdb_channel("mlx90640.mid", "Center spot", "\xc2\xb0""C", "MLX90640 @ 0x33", 1);
    /* the Tab5's own sensors (onboard.c on the device) */
    static const char *const OB[][4] = {
        { "imu.ay", "Accel Y", "g", "3" }, { "imu.az", "Accel Z", "g", "3" },
        { "imu.gx", "Rotation X", "\xc2\xb0/s", "1" }, { "imu.gy", "Rotation Y", "\xc2\xb0/s", "1" }, { "imu.gz", "Rotation Z", "\xc2\xb0/s", "1" },
        { "imu.pitch", "Pitch", "\xc2\xb0", "1" }, { "imu.roll", "Roll", "\xc2\xb0", "1" }, { "imu.temp", "Inside temp", "\xc2\xb0""C", "1" },
        { "bat.pct", "Battery", "%", "0" }, { "bat.v", "Battery voltage", "V", "2" }, { "bat.ma", "Battery current", "mA", "0" },
        { "mic.level", "Sound level", "dBFS", "1" },
    };
    for (int i = 0; i < 12; i++)
        s_ob[i] = tsdb_channel(OB[i][0], OB[i][1], OB[i][2], i < 8 ? "BMI270 (inside)" : i < 11 ? "INA226 (battery)" : "Microphones (inside)", OB[i][3][0] - '0');
    lv_timer_create(sim_onboard, 100, NULL);
    lv_timer_create(sim_sense, 100, NULL);
    lv_timer_create(sim_air, 2000, NULL);
    s_th_timer = lv_timer_create(sim_thermal, 250, NULL);
}

/* Web Sharing: no server in the simulator, only its state */
static plat_web_status_t s_web;
bool plat_web_start(bool files, bool metrics, char *err, size_t n)
{
    (void)err; (void)n;
    s_web.running = true; s_web.files = files; s_web.metrics = metrics;
    snprintf(s_web.ip, sizeof s_web.ip, "192.168.1.50");
    return true;
}
void plat_web_stop(void) { s_web.running = false; }
void plat_web_allow_upload(bool on) { (void)on; }
void plat_web_allow_mesh(bool on) { (void)on; }
/* the microSD card: a made-up 32 GB one. Formatting only waits a moment: it never erases sim/root. */
void plat_card_info(plat_card_t *c)
{
    memset(c, 0, sizeof *c);
    c->state = PLAT_CARD_OK;
    snprintf(c->product, sizeof c->product, "SD32G");
    c->capacity_mb = 30436;
    c->total = (uint64_t)30420 << 20;
    c->free = (uint64_t)27310 << 20;
    c->khz = 40000;
    c->bus_width = 4;
    c->cluster = 32768;
    snprintf(c->fs, sizeof c->fs, "FAT32");
}
bool plat_card_format(char *err, size_t n)
{
    (void)err; (void)n;
    uint32_t t0 = sim_ms();
    while (sim_ms() - t0 < 2500) usleep(2000);          /* 2.5 s of the script's time */
    return true;
}
/* native apps are RISC-V code for the Tab5: the simulator lists them but can't run them */
bool plat_app_run(const char *elf_path, const char *arg, char *err, size_t n)
{
    (void)elf_path; (void)arg;
    snprintf(err, n, "Native apps run only on the Tab5, not in the simulator.");
    return false;
}
size_t plat_app_memory(const char *elf_path) { (void)elf_path; return 0; }
/* The hotspot: up a second and a half after it's asked for, with one phone on it. Made-up name
 * and password. */
static struct { bool on; uint32_t up_at; } s_hs;
void plat_hotspot(bool on) { if (on != s_hs.on) { s_hs.on = on; s_hs.up_at = on ? sim_ms() + 1500 : 0; } }
void plat_hotspot_status(plat_hotspot_t *s)
{
    memset(s, 0, sizeof *s);
    s->on = s_hs.on;
    s->up = s_hs.on && sim_ms() >= s_hs.up_at;
    snprintf(s->ssid, sizeof s->ssid, "Bench OS 1A2B");
    snprintf(s->pass, sizeof s->pass, "sim7hotspot4");
    if (s->up) { snprintf(s->ip, sizeof s->ip, "192.168.4.1"); s->clients = 1; }
}
void plat_web_status(plat_web_status_t *s)
{
    *s = s_web;
    if (!s->running) s->ip[0] = 0;
    s->requests = s_web.running ? 3 : 0;
    plat_wifi_status_t ws;
    plat_wifi_status(&ws);
    if (ws.state != PW_CONNECTED) s->ip[0] = 0;
    plat_hotspot_t hs;
    plat_hotspot_status(&hs);
    snprintf(s->hotspot_ip, sizeof s->hotspot_ip, "%s", hs.ip);
}

/* Map downloads: the simulator only pretends, a few tiles a step */
static plat_map_status_t s_maps;
bool plat_maps_download(const map_area_t *areas, int n, char *err, size_t en)
{
    (void)err; (void)en;
    memset(&s_maps, 0, sizeof s_maps);
    for (int i = 0; i < n; i++) s_maps.total += map_area_tiles(&areas[i]);
    s_maps.running = true;
    return true;
}
void plat_maps_cancel(void) { if (s_maps.running) { s_maps.running = false; s_maps.finished = s_maps.canceled = true; } }
void plat_maps_status(plat_map_status_t *s)
{
    if (s_maps.running) {
        uint32_t k = s_maps.total / 20 + 1;
        s_maps.done = s_maps.done + k > s_maps.total ? s_maps.total : s_maps.done + k;
        s_maps.fetched = s_maps.done;
        s_maps.bytes = (uint64_t)s_maps.fetched * MAPS_TILE_KB * 1024;
        if (s_maps.done >= s_maps.total) { s_maps.running = false; s_maps.finished = true; }
    }
    *s = s_maps;
}

/* USB disk mode: the simulator only keeps the state */
static bool s_disk;
bool plat_disk_mode_start(char *err, size_t n) { (void)err; (void)n; s_disk = true; return true; }
void plat_disk_mode_stop(void) { s_disk = false; }
bool plat_disk_mode(void) { return s_disk; }

/* Bluetooth bridge: the simulator only keeps the switch */
static plat_ble_status_t s_ble;
bool plat_ble_bridge(bool on, char *err, size_t n) { (void)err; (void)n; s_ble.on = s_ble.ready = on; return true; }
void plat_ble_bridge_status(plat_ble_status_t *s) { *s = s_ble; }
