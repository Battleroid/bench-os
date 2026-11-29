// Serial console on the USB-C port (USB Serial/JTAG). Commands:
//   stats   frame rate, render time, free internal RAM and PSRAM (one line)
//   shot    screenshot: "SHOT <w> <h>", base64 RGB565 lines, "SHOT END" (tools/shot.py)
//   keys    toggle logging of keyboard events
#include <dirent.h>
#include <stdio.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>
#include "esp_console.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "mbedtls/base64.h"
#include "lvgl.h"
#include "t5_ui/t5_ui.h"
#include "t5kbd.h"
#include "t5desk/wm.h"
#include "t5desk/rec.h"
#include "t5desk/app.h"
#include "t5desk/lrt.h"
#include "t5_time/t5_time.h"
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "console.h"

static bool s_log_keys = true;

static int cmd_stats(int argc, char **argv)
{
    (void)argc; (void)argv;
    t5_ui_stats_t st;
    t5_ui_get_stats(&st);
    printf("STATS fps=%lu render_avg_us=%lu render_max_us=%lu kpx=%lu copy_us=%lu loop_max_ms=%lu "
           "int_free=%u int_min=%u psram_free=%u kbd=%d\n",
           (unsigned long)st.fps, (unsigned long)st.render_us_avg, (unsigned long)st.render_us_max,
           (unsigned long)st.render_kpx_avg, (unsigned long)st.copy_us_avg, (unsigned long)st.ui_loop_max_ms,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), t5kbd_present());
    return 0;
}

static lv_draw_buf_t *s_snap;
/* Blend an ARGB8888 layer snapshot (menubar, menus, alerts, touch-lock overlay) over the screen. */
static void blend_layer(lv_obj_t *layer)
{
    if (!lv_obj_get_child_count(layer)) return;
    lv_draw_buf_t *top = lv_snapshot_take(layer, LV_COLOR_FORMAT_ARGB8888);
    if (!top) return;
    int w = LV_MIN(s_snap->header.w, top->header.w), h = LV_MIN(s_snap->header.h, top->header.h);
    for (int y = 0; y < h; y++) {
        uint16_t *d = (uint16_t *)(s_snap->data + (size_t)y * s_snap->header.stride);
        const uint8_t *s = top->data + (size_t)y * top->header.stride;
        for (int x = 0; x < w; x++, s += 4) {
            unsigned a = s[3];
            if (!a) continue;
            unsigned r = s[2], g = s[1], b = s[0];
            if (a < 255) {
                unsigned dv = d[x], dr = (dv >> 11) << 3, dg = ((dv >> 5) & 63) << 2, db = (dv & 31) << 3;
                r = (r * a + dr * (255 - a)) / 255; g = (g * a + dg * (255 - a)) / 255; b = (b * a + db * (255 - a)) / 255;
            }
            d[x] = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
        }
    }
    lv_draw_buf_destroy(top);
}
static void take_snap(void *arg)
{
    (void)arg;
    s_snap = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);
    if (!s_snap) return;
    blend_layer(lv_layer_top());
    blend_layer(lv_layer_sys());
}

static int cmd_shot(int argc, char **argv)
{
    (void)argc; (void)argv;
    s_snap = NULL;
    if (t5_ui_sync(take_snap, NULL, 3000) != T5_OK || !s_snap) { printf("SHOT FAIL\n"); return 1; }
    int w = s_snap->header.w, h = s_snap->header.h, stride = s_snap->header.stride;
    printf("SHOT %d %d\n", w, h);
    unsigned char out[100];          /* 96 base64 chars + NUL */
    size_t olen;
    for (int y = 0; y < h; y++) {
        const uint8_t *row = s_snap->data + (size_t)y * stride;
        for (int x = 0; x < w * 2; x += 72) {            /* 72 bytes -> 96 base64 chars */
            int n = w * 2 - x < 72 ? w * 2 - x : 72;
            mbedtls_base64_encode(out, sizeof out, &olen, row + x, n);
            fwrite(out, 1, olen, stdout);
            fputc('\n', stdout);
        }
    }
    printf("SHOT END\n");
    fflush(stdout);
    lv_draw_buf_destroy(s_snap);
    s_snap = NULL;
    return 0;
}

/* ---- injected touch (tap / drag) for scripted tests on the device ---------------------- */
static volatile int s_inj_x, s_inj_y, s_inj_down;
static void inj_read(lv_indev_t *in, lv_indev_data_t *d)
{
    (void)in;
    d->point.x = s_inj_x;
    d->point.y = s_inj_y;
    d->state = s_inj_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}
static void inj_create(void *arg)
{
    (void)arg;
    lv_indev_t *in = lv_indev_create();
    lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(in, inj_read);
}
static void inj_wait(int ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }
static int cmd_tap(int argc, char **argv)
{
    if (argc < 3) { printf("usage: tap X Y [double]\n"); return 1; }
    s_inj_x = atoi(argv[1]); s_inj_y = atoi(argv[2]);
    int n = argc > 3 ? 2 : 1;
    for (int i = 0; i < n; i++) { s_inj_down = 1; inj_wait(90); s_inj_down = 0; inj_wait(110); }
    printf("TAP %d %d\n", s_inj_x, s_inj_y);
    return 0;
}
static int cmd_drag(int argc, char **argv)
{
    if (argc < 5) { printf("usage: drag X1 Y1 X2 Y2\n"); return 1; }
    int x1 = atoi(argv[1]), y1 = atoi(argv[2]), x2 = atoi(argv[3]), y2 = atoi(argv[4]);
    s_inj_x = x1; s_inj_y = y1; s_inj_down = 1; inj_wait(80);
    for (int i = 1; i <= 15; i++) { s_inj_x = x1 + (x2 - x1) * i / 15; s_inj_y = y1 + (y2 - y1) * i / 15; inj_wait(35); }
    s_inj_down = 0; inj_wait(120);
    printf("DRAG done\n");
    return 0;
}
typedef struct { uint32_t key; uint8_t mods; } chord_t;
static void chord_ui(void *p) { chord_t *c = p; wm_key(c->key, c->mods); free(c); }
static int cmd_chord(int argc, char **argv)
{
    if (argc < 2) { printf("usage: chord KEY   (Ctrl+KEY)\n"); return 1; }
    chord_t *c = malloc(sizeof *c);
    c->key = (uint8_t)argv[1][0];
    c->mods = 0x04;
    t5_ui_async(chord_ui, c);
    return 0;
}

/* date YYYY-MM-DD HH:MM [TZ]: sets the clock (as local time in TZ, a POSIX zone such as
 * "PST8PDT,M3.2.0,M11.1.0"; default UTC) and the RTC that keeps it across power-off. */
static int cmd_date(int argc, char **argv)
{
    if (argc < 3) {
        struct tm tm;
        if (t5_time_valid() && t5_time_local(&tm)) printf("DATE %04d-%02d-%02d %02d:%02d\n", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min);
        else printf("DATE not set\n");
        return 0;
    }
    if (argc > 3) t5_time_set_tz(argv[3]);
    struct tm tm = { 0 };
    if (sscanf(argv[1], "%d-%d-%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday) != 3 || sscanf(argv[2], "%d:%d", &tm.tm_hour, &tm.tm_min) != 2) {
        printf("usage: date YYYY-MM-DD HH:MM [TZ]\n");
        return 1;
    }
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    tm.tm_isdst = -1;
    time_t t = mktime(&tm);      /* local time in the current zone */
    t5_err_t e = t5_time_set(t, T5_TIME_SRC_USER);
    printf("DATE %s\n", e == T5_OK ? "set" : t5_err_str(e));
    return e != T5_OK;
}

static int cmd_keys(int argc, char **argv)
{
    (void)argc; (void)argv;
    s_log_keys = !s_log_keys;
    printf("key logging %s\n", s_log_keys ? "on" : "off");
    return 0;
}

static int cmd_kbd(int argc, char **argv) { (void)argc; (void)argv; t5kbd_debug(); return 0; }

/* rec start [INTERVAL_MS] [CHANNEL_ID ...] | rec stop | rec   (data recorder to /sd/logs) */
typedef struct { int argc; char **argv; } rec_args_t;
static void rec_ui(void *p)
{
    rec_args_t *a = p;
    if (a->argc >= 2 && !strcmp(a->argv[1], "start")) {
        rec_cfg_t c = { 0 };
        if (a->argc >= 3) c.interval_ms = (uint32_t)atoi(a->argv[2]);
        for (int i = 3; i < a->argc && c.n < REC_MAX_CH; i++) snprintf(c.ch[c.n++], sizeof c.ch[0], "%s", a->argv[i]);
        rec_start(&c);
    } else if (a->argc >= 2 && !strcmp(a->argv[1], "stop")) rec_stop();
}
/* lua [-p none|all|sensors,gpio,i2c,files] [-m KB] CODE: run code as a throwaway app (its folder is
 * /data/apps/serial); print goes to the serial port, then "LUA END ok" or the error. */
static void lua_out(void *ctx, const char *t) { (void)ctx; printf("LUA> %s\n", t); }
static void lua_end(void *ctx, const char *err) { (void)ctx; printf("LUA END %s\n", err ? err : "ok"); }
typedef struct { const char *code; uint32_t perms; int mem; bool ok; } luacmd_t;
static void lua_ui(void *p)
{
    luacmd_t *c = p;
    lrt_cfg_t cfg = { .name = "serial", .dir = "/data/apps/serial", .source = c->code, .chunkname = "serial", .perms = c->perms,
                      .mem_kb = c->mem, .print = lua_out, .ended = lua_end };
    c->ok = lrt_start(&cfg) != NULL;
}
static int cmd_lua(int argc, char **argv)
{
    luacmd_t c = { .perms = LP_ALL };
    int i = 1;
    for (; i + 1 < argc && argv[i][0] == '-'; i += 2) {
        if (!strcmp(argv[i], "-m")) c.mem = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "-p")) {
            const char *s = argv[i + 1];
            c.perms = !strcmp(s, "all") ? LP_ALL : 0;
            if (strstr(s, "sensors")) c.perms |= LP_SENSORS;
            if (strstr(s, "gpio")) c.perms |= LP_GPIO;
            if (strstr(s, "i2c")) c.perms |= LP_I2C;
            if (strstr(s, "files")) c.perms |= LP_FILES;
            if (strstr(s, "uart")) c.perms |= LP_UART;
        }
    }
    if (i >= argc) { printf("usage: lua [-p PERMS] [-m KB] CODE\n"); return 1; }
    c.code = argv[i];
    t5_ui_sync(lua_ui, &c, 3000);
    if (!c.ok) printf("LUA END couldn't start\n");
    return 0;
}

/* launch DIR: start a Lua app package (asks for permissions on screen the first time) */
static void launch_ui(void *p) { lrt_launch(p); }
static int cmd_launch(int argc, char **argv)
{
    if (argc < 2) { printf("usage: launch /data/apps/NAME\n"); return 1; }
    char dir[160];
    snprintf(dir, sizeof dir, "%s", argv[1]);
    t5_ui_sync(launch_ui, dir, 3000);
    printf("LAUNCH %s\n", dir);
    return 0;
}

/* ls PATH: names and sizes in a folder */
static int cmd_ls(int argc, char **argv)
{
    const char *p = argc > 1 ? argv[1] : "/sd";
    DIR *d = opendir(p);
    if (!d) { printf("LS cannot open %s\n", p); return 1; }
    struct dirent *de;
    while ((de = readdir(d))) {
        char f[300];
        struct stat st;
        snprintf(f, sizeof f, "%s/%s", p, de->d_name);
        if (stat(f, &st) == 0) printf("%10ld %s%s\n", (long)st.st_size, de->d_name, S_ISDIR(st.st_mode) ? "/" : "");
    }
    closedir(d);
    printf("LS END\n");
    return 0;
}

/* open APP [ARG]: open an app as the system menu would (testing) */
typedef struct { char id[32], arg[96]; bool has_arg; } open_t;
static void open_ui(void *p) { open_t *o = p; printf("OPEN %s %s\n", o->id, app_open(o->id, o->has_arg ? o->arg : NULL) ? "ok" : "unknown app"); }
static int cmd_open(int argc, char **argv)
{
    if (argc < 2) { printf("usage: open APP [ARG]\n"); return 1; }
    open_t o = { 0 };
    snprintf(o.id, sizeof o.id, "%s", argv[1]);
    if (argc > 2) { snprintf(o.arg, sizeof o.arg, "%s", argv[2]); o.has_arg = true; }
    t5_ui_sync(open_ui, &o, 3000);
    return 0;
}

/* head PATH [LINES]: print the start of a file (logs, settings) */
static int cmd_head(int argc, char **argv)
{
    if (argc < 2) { printf("usage: head PATH [LINES]\n"); return 1; }
    FILE *f = fopen(argv[1], "r");
    if (!f) { printf("HEAD cannot open %s\n", argv[1]); return 1; }
    int n = argc > 2 ? atoi(argv[2]) : 10;
    char line[256];
    while (n-- > 0 && fgets(line, sizeof line, f)) fputs(line, stdout);
    fclose(f);
    printf("HEAD END\n");
    return 0;
}

static int cmd_rec(int argc, char **argv)
{
    rec_args_t a = { argc, argv };
    t5_ui_sync(rec_ui, &a, 2000);
    rec_status_t st;
    rec_status(&st);
    printf("REC %s path=%s rows=%lu ch=%d bytes=%llu every=%lums err=\"%s\"\n", st.active ? "on" : "off", st.path[0] ? st.path : "-",
           (unsigned long)st.rows, st.channels, (unsigned long long)st.bytes, (unsigned long)st.interval_ms, st.error);
    return st.error[0] ? 1 : 0;
}

void console_key_event(const t5kbd_event_t *ev)
{
    if (!s_log_keys) return;
    printf("KEY %s code=0x%02X key=%lu mods=0x%02X\n", ev->down ? "down" : "up", ev->code, (unsigned long)ev->key, ev->mods);
}

void console_start(void)
{
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t cfg = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    cfg.prompt = "tab5desk> ";
    esp_console_dev_usb_serial_jtag_config_t dev = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    if (esp_console_new_repl_usb_serial_jtag(&dev, &cfg, &repl) != ESP_OK) { ESP_LOGE("console", "no REPL"); return; }
    const esp_console_cmd_t cmds[] = {
        { .command = "stats", .help = "frame rate and memory", .func = cmd_stats },
        { .command = "shot", .help = "screenshot as base64 RGB565", .func = cmd_shot },
        { .command = "kbd", .help = "keyboard bus debug", .func = cmd_kbd },
        { .command = "tap", .help = "inject a tap: tap X Y [double]", .func = cmd_tap },
        { .command = "drag", .help = "inject a drag: drag X1 Y1 X2 Y2", .func = cmd_drag },
        { .command = "chord", .help = "send Ctrl+KEY to the window manager", .func = cmd_chord },
        { .command = "date", .help = "show or set the clock: date YYYY-MM-DD HH:MM [TZ]", .func = cmd_date },
        { .command = "keys", .help = "toggle keyboard event logging", .func = cmd_keys },
        { .command = "lua", .help = "run Lua: lua [-p none|all|gpio,...] [-m KB] CODE", .func = cmd_lua },
        { .command = "launch", .help = "start a Lua app: launch /data/apps/NAME", .func = cmd_launch },
        { .command = "ls", .help = "list a folder: ls PATH", .func = cmd_ls },
        { .command = "open", .help = "open an app: open APP [ARG]", .func = cmd_open },
        { .command = "head", .help = "print a file's first lines: head PATH [LINES]", .func = cmd_head },
        { .command = "rec", .help = "data recorder: rec start [MS] [CH...] | rec stop | rec", .func = cmd_rec },
    };
    for (size_t i = 0; i < sizeof cmds / sizeof cmds[0]; i++) esp_console_cmd_register(&cmds[i]);
    t5_ui_sync(inj_create, NULL, 1000);
    esp_console_start_repl(repl);
}
