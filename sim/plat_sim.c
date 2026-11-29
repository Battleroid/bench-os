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
bool plat_i2c_write(uint8_t addr, const uint8_t *d, size_t n) { (void)d; (void)n; return addr == 0x77; }
bool plat_i2c_read(uint8_t addr, const uint8_t *wr, size_t wn, uint8_t *rd, size_t rn)
{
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
void sim_sensors_start(void)
{
    s_ch_t = tsdb_channel("bmp390.temp", "Temperature", "\xc2\xb0""C", "BMP390 @ 0x77", 2);
    s_ch_p = tsdb_channel("bmp390.press", "Pressure", "hPa", "BMP390 @ 0x77", 2);
    s_ch_a = tsdb_channel("imu.ax", "Accel X", "g", "BMI270", 3);
    s_ch_c = tsdb_channel("tab5.chip", "Chip temp", "\xc2\xb0""C", "ESP32-P4", 1);
    lv_timer_create(sim_sense, 100, NULL);
}
