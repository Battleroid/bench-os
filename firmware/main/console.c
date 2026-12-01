// Serial console on the USB-C port (USB Serial/JTAG). Commands:
//   stats   frame rate, render time, free internal RAM and PSRAM (one line)
//   shot    screenshot: "SHOT <w> <h>", base64 RGB565 lines, "SHOT END" (tools/shot.py)
//   keys    toggle logging of keyboard events
#include <dirent.h>
#include <stdio.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "esp_console.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "mbedtls/base64.h"
#include "lvgl.h"
#include "t5_ui/t5_ui.h"
#include "t5_ui/plane.h"
#include "t5_ui/ui_diag.h"
#include "t5_usb/usb.h"
#include "t5_display/t5_display.h"
#include "t5kbd.h"
#include "t5desk/wm.h"
#include "t5desk/widgets.h"
#include "t5desk/rec.h"
#include "t5desk/app.h"
#include "t5desk/plat.h"
#include "t5desk/lrt.h"
#include "t5_time/t5_time.h"
#include "t5_wifi/wifi.h"
#include "t5_storage/secret.h"
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "console.h"
#include "sensors.h"
#include "t5_bsp/xpin.h"

static bool s_log_keys = true;

/* backpack on|off: switch the backpack's 5 V (EXT5V_EN), the same as unplugging every sensor */
static int cmd_backpack(int argc, char **argv)
{
    if (argc < 2 || (strcmp(argv[1], "on") && strcmp(argv[1], "off"))) { printf("usage: backpack on|off\n"); return 1; }
    t5_xpin_output(T5_XP_EXT5V_EN, !strcmp(argv[1], "on"));
    printf("BACKPACK %s\n", argv[1]);
    return 0;
}
/* rx PATH SIZE: receive a file in binary, much faster than putb (tools/rxsend.py). The host sends
 * blocks of RX_BLK bytes (the last one shorter), each followed by its CRC-32 (little-endian, as
 * zlib's); the device answers "RXOK n" (n blocks kept: send the next) or "RXBAD n" (send block n
 * again). Read straight from the USB driver, below the console's line handling. */
#include "driver/usb_serial_jtag.h"
#include "esp_rom_crc.h"
#define RX_BLK 8192
static int cmd_rx(int argc, char **argv)
{
    if (argc < 3) { printf("usage: rx PATH SIZE\n"); return 1; }
    long size = atol(argv[2]);
    char dir[200];
    snprintf(dir, sizeof dir, "%s", argv[1]);
    char *sl = strrchr(dir, '/');
    if (sl && sl != dir) { *sl = 0; plat_mkdir(dir); }
    FILE *f = fopen(argv[1], "wb");
    if (!f || size < 0) { printf("RXFAIL cannot open %s\n", argv[1]); if (f) fclose(f); return 1; }
    uint8_t *buf = heap_caps_malloc(RX_BLK + 4, MALLOC_CAP_SPIRAM);
    if (!buf) { fclose(f); printf("RXFAIL no memory\n"); return 1; }
    setvbuf(f, NULL, _IOFBF, 32768);
    uint8_t junk[64];                                        /* the command line's leftover newline */
    while (usb_serial_jtag_read_bytes(junk, sizeof junk, pdMS_TO_TICKS(30)) > 0) {}
    printf("RXREADY\n");
    fflush(stdout);
    long got = 0;
    int blk = 0, bad = 0;
    while (got < size && bad < 20) {
        int want = (int)LV_MIN((long)RX_BLK, size - got) + 4, n = 0;
        while (n < want) {
            int r = usb_serial_jtag_read_bytes(buf + n, (uint32_t)(want - n), pdMS_TO_TICKS(3000));
            if (r <= 0) break;
            n += r;
        }
        uint32_t crc = buf[want - 4] | buf[want - 3] << 8 | buf[want - 2] << 16 | (uint32_t)buf[want - 1] << 24;
        if (n == want && esp_rom_crc32_le(0, buf, (uint32_t)(want - 4)) == crc && fwrite(buf, 1, (size_t)(want - 4), f) == (size_t)(want - 4)) {
            got += want - 4;
            blk++;
            bad = 0;
            printf("RXOK %d\n", blk);
        } else {
            bad++;
            uint8_t junk[256];                                   /* drop the rest of a broken block */
            while (usb_serial_jtag_read_bytes(junk, sizeof junk, pdMS_TO_TICKS(100)) > 0) {}
            printf("RXBAD %d\n", blk);
        }
        fflush(stdout);
    }
    bool ok = fclose(f) == 0 && got == size;
    heap_caps_free(buf);
    printf(ok ? "RXDONE %ld\n" : "RXFAIL after %ld bytes\n", got);
    return ok ? 0 : 1;
}
/* thermal [HZ]: the thermal camera's updates a second (1 .. 32) */
static int cmd_thermal(int argc, char **argv)
{
    bool limited;
    int hz = plat_thermal_rate(argc > 1 ? atoi(argv[1]) : 0, &limited);
    printf("THERMAL rate=%d%s\n", hz, limited ? " (limited by the bus)" : "");
    return 0;
}
/* windows: what's open (on the UI task), for checking that closing really closes */
static void win_line(const char *app, const char *title, bool active, void *arg)
{
    (void)arg;
    printf("WIN %s%s | %s\n", active ? "* " : "", app, title);
    fflush(stdout);
}
static void win_ui(void *arg) { (void)arg; wm_list(win_line, NULL); printf("WINDOWS END %d\n", wm_count()); }
static int cmd_windows(int argc, char **argv)
{
    (void)argc; (void)argv;
    return t5_ui_sync(win_ui, NULL, 2000) == T5_OK ? 0 : 1;
}
/* meshsend TEXT: one broadcast on the primary channel, the same call as the Mesh app's Send */
#include "t5desk/mesh.h"
static int cmd_meshsend(int argc, char **argv)
{
    if (argc < 2) { printf("usage: meshsend TEXT\n"); return 1; }
    char t[200] = "";
    for (int i = 1; i < argc; i++) { if (i > 1) strncat(t, " ", sizeof t - strlen(t) - 1); strncat(t, argv[i], sizeof t - strlen(t) - 1); }
    bool ok = mesh_send_text(0, MESH_BROADCAST, t);
    printf("MESHSEND %s \"%s\"\n", ok ? "queued" : "failed (no node ready, or too long)", t);
    return ok ? 0 : 1;
}
/* sensors: the air sensors' health, and every tsdb channel's latest value */
static int cmd_sensors(int argc, char **argv)
{
    (void)argc; (void)argv;
    char b[160];
    air_stats(b, sizeof b);
    printf("%s\n", b);
    thermal_stats(b, sizeof b);
    printf("%s\n", b);
    for (int i = 0; i < tsdb_count(); i++) {
        tsdb_info_t in;
        float v;
        uint32_t t;
        if (!tsdb_info(i, &in)) continue;
        uint32_t now = (uint32_t)(esp_timer_get_time() / 1000), seen = tsdb_seen(i);
        char want[24] = "";
        if (seen) snprintf(want, sizeof want, " wanted=%lums", (unsigned long)(now - seen));   /* last asked for (charts, logs, alerts) */
        if (tsdb_last(i, &v, &t)) printf("  %-16s %10.*f %-5s %s%s age=%lums%s\n", in.id, in.decimals, v, in.unit, in.source, in.live ? "" : " (gone)", (unsigned long)(now - t), want);
        else printf("  %-16s        --       %s%s\n", in.id, in.source, want);
    }
    return 0;
}

static int cmd_stats(int argc, char **argv)
{
    (void)argc; (void)argv;
    t5_ui_stats_t st;
    t5_ui_get_stats(&st);
    plat_usage_t u;
    plat_usage(&u);                                  /* busy % per core since the previous call */
    t5_ui_plane_stats_t ps;
    t5_ui_plane_stats(&ps);
    printf("STATS cpu0=%d cpu1=%d planes_fast=%lu planes_slow=%lu ", u.cpu[0], u.cpu[1], (unsigned long)ps.fast, (unsigned long)ps.slow);
    printf("fps=%lu render_avg_us=%lu render_max_us=%lu kpx=%lu copy_us=%lu loop_max_ms=%lu "
           "int_free=%u int_min=%u psram_free=%u kbd=%d backlight=%d\n",
           (unsigned long)st.fps, (unsigned long)st.render_us_avg, (unsigned long)st.render_us_max,
           (unsigned long)st.render_kpx_avg, (unsigned long)st.copy_us_avg, (unsigned long)st.ui_loop_max_ms,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), t5kbd_present(), t5_display_effective_brightness());
    return 0;
}

static int cmd_maps(int argc, char **argv)
{
    char err[96] = "";
    if (argc >= 6) {
        map_area_t a = map_area_around(atof(argv[1]), atof(argv[2]), atof(argv[3]), atoi(argv[4]), atoi(argv[5]));
        if (!plat_maps_download(&a, 1, err, sizeof err)) printf("MAPS error: %s\n", err);
    } else if (argc == 2 && !strcmp(argv[1], "stop")) plat_maps_cancel();
    plat_map_status_t s;
    plat_maps_status(&s);
    printf("MAPS %s total=%lu done=%lu fetched=%lu skipped=%lu blank=%lu failed=%lu bytes=%llu err=\"%s\"\n", s.running ? "running" : s.finished ? "finished" : "idle",
           (unsigned long)s.total, (unsigned long)s.done, (unsigned long)s.fetched, (unsigned long)s.skipped, (unsigned long)s.blank, (unsigned long)s.failed,
           (unsigned long long)s.bytes, s.error);
    return 0;
}

static int cmd_web(int argc, char **argv)
{
    char err[96] = "";
    if (argc > 1 && !strcmp(argv[1], "stop")) plat_web_stop();
    else if (argc > 1 && !strcmp(argv[1], "start")) {
        plat_web_allow_upload(plat_setting_get("web_upload", 0));     /* as the Web Sharing window has it */
        plat_web_allow_mesh(plat_setting_get("web_mesh", 0));
        if (!plat_web_start(true, true, err, sizeof err)) printf("WEB error: %s\n", err);
    }
    plat_web_status_t st;
    plat_web_status(&st);
    printf("WEB %s ip=%s requests=%lu files=%d metrics=%d\n", st.running ? "on" : "off", st.ip, (unsigned long)st.requests, st.files, st.metrics);
    return 0;
}

bool raw_key_inject(uint32_t key);   /* main.c */
static int cmd_gamekey(int argc, char **argv)
{
    if (argc < 2) return 1;
    const char *k = argv[1];
    uint32_t key = !strcmp(k, "esc") ? LV_KEY_ESC : !strcmp(k, "enter") ? LV_KEY_ENTER : !strcmp(k, "up") ? LV_KEY_UP
                 : !strcmp(k, "down") ? LV_KEY_DOWN : (uint32_t)(unsigned char)k[0];
    printf("GAMEKEY %s %s\n", k, raw_key_inject(key) ? "sent" : "no game has the keys");
    return 0;
}

static int cmd_disk(int argc, char **argv)
{
    char err[128] = "";
    bool ok;
    if (argc > 1 && atoi(argv[1]) > 0) ok = t5_usbc_set_mode(T5_USBC_STORAGE, (uint32_t)atoi(argv[1])) == T5_OK;   /* disk SECONDS: with a timeout */
    else ok = plat_disk_mode_start(err, sizeof err);
    printf("DISK %s %s\n", ok ? "sharing" : "error", err);
    return 0;
}

static int cmd_ble(int argc, char **argv)
{
    char err[96] = "";
    void ble_bridge_trace(bool on);
    if (argc > 1 && !strcmp(argv[1], "trace")) ble_bridge_trace(argc < 3 || strcmp(argv[2], "off"));
    if (argc > 1 && (!strcmp(argv[1], "on") || !strcmp(argv[1], "off")) && !plat_ble_bridge(!strcmp(argv[1], "on"), err, sizeof err))
        printf("BLE error: %s\n", err);
    plat_ble_status_t s;
    plat_ble_bridge_status(&s);
    printf("BLE %s ready=%d phone=%d to_phone=%lu from_phone=%lu dropped=%lu\n", s.on ? "on" : "off", s.ready, s.connected,
           (unsigned long)s.to_phone, (unsigned long)s.from_phone, (unsigned long)s.dropped);
    return 0;
}

static int cmd_frames(int argc, char **argv)
{
    (void)argc; (void)argv;
    static t5_ui_frame_rec_t r[T5_UI_FRAME_LOG];
    int n = t5_ui_frame_log(r, T5_UI_FRAME_LOG);
    for (int i = 0; i < n; i++) {
        printf("FRAME t=%lu render=%lu px=%lu areas=%lu ppa=%lu/%lu wait=%lu flushwait=%lu area=%d,%d-%d,%d\n",
               (unsigned long)r[i].start_ms, (unsigned long)r[i].render_us, (unsigned long)r[i].px, (unsigned long)r[i].nareas,
               (unsigned long)r[i].ppa_us, (unsigned long)r[i].ppa_n, (unsigned long)r[i].wait_us, (unsigned long)r[i].flush_wait_us,
               r[i].x1, r[i].y1, r[i].x2, r[i].y2);
        vTaskDelay(pdMS_TO_TICKS(5));
    }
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
    if (!lv_obj_has_flag(lv_layer_top(), LV_OBJ_FLAG_HIDDEN)) blend_layer(lv_layer_top());   /* hidden while an app is full screen */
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
        if ((y & 31) == 31) vTaskDelay(1);              /* let the idle task in: the dump takes seconds */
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
    if (argc < 5) { printf("usage: drag X1 Y1 X2 Y2 [STEPS] [MS]\n"); return 1; }
    int x1 = atoi(argv[1]), y1 = atoi(argv[2]), x2 = atoi(argv[3]), y2 = atoi(argv[4]);
    int steps = argc > 5 ? LV_CLAMP(1, atoi(argv[5]), 400) : 15, ms = argc > 6 ? LV_CLAMP(5, atoi(argv[6]), 200) : 35;   /* a finger: 60 steps of 16 ms */
    s_inj_x = x1; s_inj_y = y1; s_inj_down = 1; inj_wait(80);
    for (int i = 1; i <= steps; i++) { s_inj_x = x1 + (x2 - x1) * i / steps; s_inj_y = y1 + (y2 - y1) * i / steps; inj_wait(ms); }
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

/* Wi-Fi: status, on, off, scan, list (saved), join SSID (saved or open networks only: a password
 * typed here would echo on the console, so new secured networks are joined from the Network
 * panel), forget SSID, leave. */
static int cmd_wifi(int argc, char **argv)
{
    const char *op = argc > 1 ? argv[1] : "status";
    if (!strcmp(op, "on") || !strcmp(op, "off")) t5_wifi_enable(!strcmp(op, "on"));
    else if (!strcmp(op, "scan")) {
        t5_wifi_scan();
        for (int i = 0; i < 80 && !t5_wifi_scanning(); i++) vTaskDelay(pdMS_TO_TICKS(25));
        for (int i = 0; i < 400 && t5_wifi_scanning(); i++) vTaskDelay(pdMS_TO_TICKS(25));
        t5_wifi_ap_t ap[T5_WIFI_MAX_SCAN];
        int n = t5_wifi_scan_results(ap, T5_WIFI_MAX_SCAN);
        for (int i = 0; i < n; i++) printf("AP %4d dBm ch%-2u %s%s %s\n", ap[i].rssi, ap[i].channel, ap[i].secured ? "secured" : "open   ",
                                           ap[i].saved ? " saved" : "      ", ap[i].ssid);
        printf("SCAN END %d\n", n);
    } else if (!strcmp(op, "list")) {
        char s[T5_WIFI_MAX_SAVED][T5_WIFI_SSID_LEN];
        int n = t5_wifi_saved(s, T5_WIFI_MAX_SAVED);
        for (int i = 0; i < n; i++) printf("SAVED %s\n", s[i]);
        printf("SAVED END %d\n", n);
    } else if (!strcmp(op, "join") && argc > 2) t5_wifi_connect(argv[2], NULL, false);
    else if (!strcmp(op, "forget") && argc > 2) t5_wifi_forget(argv[2]);
    else if (!strcmp(op, "leave")) t5_wifi_disconnect();
    else if (!strcmp(op, "hotspot") && argc > 2) t5_wifi_hotspot(!strcmp(argv[2], "on"));
    else if (!strcmp(op, "sealtest")) {           /* the sealing saved networks rely on: a round trip */
        uint8_t in[200], sealed[200 + T5_SECRET_OVERHEAD], out[200];
        for (int i = 0; i < 200; i++) in[i] = (uint8_t)(i * 7 + 3);
        size_t n = 0, m = 0;
        t5_err_t a = t5_secret_seal(in, sizeof in, sealed, sizeof sealed, &n);
        t5_err_t b = a == T5_OK ? t5_secret_open(sealed, n, out, sizeof out, &m) : T5_ERR_STATE;
        printf("SEALTEST seal=%d open=%d len=%u match=%d\n", (int)a, (int)b, (unsigned)m, b == T5_OK && m == sizeof in && !memcmp(in, out, m));
        return 0;
    }
    else if (strcmp(op, "status")) { printf("usage: wifi [status|on|off|scan|list|join SSID|forget SSID|leave|hotspot on|off]\n"); return 1; }
    t5_wifi_status_t st;
    t5_wifi_status(&st);
    printf("WIFI %s enabled=%d ssid='%s' ip=%u.%u.%u.%u rssi=%d c6=%s ntp=%d err='%s'\n", t5_wifi_state_name(st.state), st.enabled,
           st.ssid, st.ip[0], st.ip[1], st.ip[2], st.ip[3], st.rssi, st.c6_version, st.time_synced, st.last_error);
    t5_wifi_hotspot_t hs;
    t5_wifi_hotspot_status(&hs);                      /* never the password */
    printf("HOTSPOT on=%d up=%d ssid='%s' ip=%u.%u.%u.%u clients=%d\n", hs.on, hs.up, hs.ssid, hs.ip[0], hs.ip[1], hs.ip[2], hs.ip[3], hs.clients);
    memset(hs.pass, 0, sizeof hs.pass);
    return 0;
}
/* tasks: each task's stack, where it lives (internal RAM or PSRAM) and how much it never used */
#include "esp_memory_utils.h"
#include "freertos/idf_additions.h"
static int cmd_tasks(int argc, char **argv)
{
    (void)argc; (void)argv;
    UBaseType_t n = uxTaskGetNumberOfTasks() + 4;
    TaskStatus_t *ts = heap_caps_malloc(n * sizeof *ts, MALLOC_CAP_SPIRAM);
    if (!ts) return 1;
    n = uxTaskGetSystemState(ts, n, NULL);
    for (UBaseType_t i = 0; i < n; i++) {
        uint8_t *base = pxTaskGetStackStart(ts[i].xHandle);
        printf("TASK %-16s prio %2u stack %s free %5u run_us %lu\n", ts[i].pcTaskName, (unsigned)ts[i].uxCurrentPriority,
               base && esp_ptr_internal(base) ? "INT " : "PSRAM", (unsigned)ts[i].usStackHighWaterMark,
               (unsigned long)ts[i].ulRunTimeCounter);
        fflush(stdout);
        vTaskDelay(pdMS_TO_TICKS(5));                  /* a burst overruns the USB console and lines get lost */
    }
    heap_caps_free(ts);
    printf("TASKS END %u\n", (unsigned)n);
    return 0;
}
/* meshcap [SECONDS]: open the USB serial device (a Meshtastic node), ask for its config the way
 * the serial API says (frame 0x94 0xC3, 16-bit big-endian length, then a ToRadio with
 * want_config_id, field 3), and hex-dump every frame that comes back. For building the codec
 * against real bytes. */
static int cmd_meshcap(int argc, char **argv)
{
    int secs = argc > 1 ? atoi(argv[1]) : 8;
    if (!t5_usb_serial_present()) { printf("MESHCAP no USB serial device\n"); return 1; }
    t5_usb_serial_t *s;
    t5_err_t e = t5_usb_serial_open(115200, &s);
    if (e != T5_OK) { printf("MESHCAP open failed (%d)\n", (int)e); return 1; }
    uint8_t wake[32];
    memset(wake, 0xC3, sizeof wake);                    /* resync bytes, harmless if not needed */
    t5_usb_serial_write(s, wake, sizeof wake, 200);
    vTaskDelay(pdMS_TO_TICKS(100));
    uint32_t id = 0x42454e43;                          /* "BENC" */
    uint8_t msg[16] = { 0x94, 0xC3, 0, 0, 0x18 };      /* field 3, varint */
    int n = 5;
    for (uint32_t v = id; ; v >>= 7) { msg[n++] = (v & 0x7f) | (v > 0x7f ? 0x80 : 0); if (v <= 0x7f) break; }
    msg[3] = (uint8_t)(n - 4);
    t5_usb_serial_write(s, msg, n, 200);
    uint8_t *buf = heap_caps_malloc(1024, MALLOC_CAP_SPIRAM);
    int st = 0, len = 0, got = 0, frames = 0, junk = 0;
    int64_t until = esp_timer_get_time() + (int64_t)secs * 1000000;
    while (esp_timer_get_time() < until) {
        uint8_t c;
        if (t5_usb_serial_read(s, &c, 1, 100) != 1) continue;
        if (st == 0) { if (c == 0x94) st = 1; else junk++; }
        else if (st == 1) st = c == 0xC3 ? 2 : (c == 0x94 ? 1 : 0);
        else if (st == 2) { len = c << 8; st = 3; }
        else if (st == 3) { len |= c; got = 0; st = len > 512 ? 0 : 4; if (len == 0) st = 0; }
        else {
            buf[got++] = c;
            if (got == len) {
                printf("FRAME %d ", len);
                for (int i = 0; i < len; i++) printf("%02x", buf[i]);
                printf("\n");
                frames++;
                st = 0;
            }
        }
    }
    heap_caps_free(buf);
    t5_usb_serial_close(s);
    printf("MESHCAP END frames=%d debug_bytes=%d\n", frames, junk);
    return 0;
}
/* putb PATH OFFSET BASE64: write a piece of a file at OFFSET (0 starts it): test files from the PC */
static int cmd_putb(int argc, char **argv)
{
    if (argc < 4) { printf("usage: putb PATH OFFSET BASE64\n"); return 1; }
    static uint8_t buf[768];
    size_t n = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (const char *c = argv[3]; *c && *c != '='; c++) {
        int v = *c >= 'A' && *c <= 'Z' ? *c - 'A' : *c >= 'a' && *c <= 'z' ? *c - 'a' + 26 : *c >= '0' && *c <= '9' ? *c - '0' + 52
              : *c == '+' ? 62 : *c == '/' ? 63 : -1;
        if (v < 0 || n >= sizeof buf) { printf("PUTB bad base64\n"); return 1; }
        acc = acc << 6 | (uint32_t)v;
        bits += 6;
        if (bits >= 8) { bits -= 8; buf[n++] = (uint8_t)(acc >> bits); }
    }
    long off = atol(argv[2]);                  /* where this piece goes: a resent piece lands in place */
    if (!off) {                                /* the first piece: make the folders it goes in */
        char dir[200];
        snprintf(dir, sizeof dir, "%s", argv[1]);
        char *sl = strrchr(dir, '/');
        if (sl && sl != dir) { *sl = 0; plat_mkdir(dir); }
    }
    FILE *f = fopen(argv[1], off ? "r+b" : "wb");
    if (!f) { printf("PUTB cannot open %s\n", argv[1]); return 1; }
    if (off) fseek(f, off, SEEK_SET);
    size_t w = fwrite(buf, 1, n, f);
    long at = ftell(f);
    fclose(f);
    printf("PUTB %u %ld\n", (unsigned)w, at);
    return w == n ? 0 : 1;
}
/* set KEY [VALUE]: read or change a Bench OS setting (tests: "set sleep_min 1") */
static int cmd_set(int argc, char **argv)
{
    if (argc < 2) { printf("usage: set KEY [VALUE]\n"); return 1; }
    if (argc > 2) plat_setting_set(argv[1], atoi(argv[2]));
    printf("SET %s=%d\n", argv[1], plat_setting_get(argv[1], -1));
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

/* elftest PATH [ARGS]: load an app ELF, run it, unload it (the loader's test) */
int elfapp_test(const char *path, int argc, char **argv);
static int cmd_elftest(int argc, char **argv)
{
    if (argc < 2) { printf("usage: elftest PATH [ARGS]\n"); return 1; }
    return elfapp_test(argv[1], argc - 1, argv + 1) ? 1 : 0;
}

/* rm PATH: delete a file or an empty folder (test files sent with rx) */
static int cmd_rm(int argc, char **argv)
{
    if (argc < 2) { printf("usage: rm PATH\n"); return 1; }
    bool ok = remove(argv[1]) == 0 || rmdir(argv[1]) == 0;            /* a file, or an empty folder */
    printf(ok ? "removed %s\n" : "cannot remove %s\n", argv[1]);
    return ok ? 0 : 1;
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
    if (ui_secret_typing) { printf("KEY %s (hidden: a password is being typed)\n", ev->down ? "down" : "up"); return; }
    printf("KEY %s code=0x%02X key=%lu mods=0x%02X\n", ev->down ? "down" : "up", ev->code, (unsigned long)ev->key, ev->mods);
}

void console_start(void)
{
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t cfg = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    cfg.prompt = "tab5desk> ";
    cfg.max_cmdline_length = 1024;           /* putb lines, long lua one-liners */
    esp_console_dev_usb_serial_jtag_config_t dev = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    if (esp_console_new_repl_usb_serial_jtag(&dev, &cfg, &repl) != ESP_OK) { ESP_LOGE("console", "no REPL"); return; }
    const esp_console_cmd_t cmds[] = {
        { .command = "stats", .help = "frame rate and memory", .func = cmd_stats },
        { .command = "maps", .help = "map download: maps LAT LON KM ZMIN ZMAX | maps stop | maps", .func = cmd_maps },
        { .command = "web", .help = "Web Sharing: web [start|stop]", .func = cmd_web },
        { .command = "gamekey", .help = "press a key for a game: gamekey esc|enter|up|down|CHAR", .func = cmd_gamekey },
        { .command = "disk", .help = "USB disk mode: the card as a drive on the computer until it ejects it: disk [SECONDS]", .func = cmd_disk },
        { .command = "ble", .help = "Meshtastic Bluetooth bridge: ble [on|off]", .func = cmd_ble },
        { .command = "frames", .help = "the last frames: render time and redrawn area", .func = cmd_frames },
        { .command = "windows", .help = "list the open windows", .func = cmd_windows },
        { .command = "rx", .help = "receive a file in binary: rx PATH SIZE (tools/rxsend.py)", .func = cmd_rx },
        { .command = "thermal", .help = "thermal camera speed: thermal [1|2|4|8|16|32]", .func = cmd_thermal },
        { .command = "meshsend", .help = "broadcast a text on the mesh: meshsend TEXT", .func = cmd_meshsend },
        { .command = "backpack", .help = "backpack power: backpack on|off (a hot-plug test)", .func = cmd_backpack },
        { .command = "sensors", .help = "sensor health and latest readings", .func = cmd_sensors },
        { .command = "shot", .help = "screenshot as base64 RGB565", .func = cmd_shot },
        { .command = "kbd", .help = "keyboard bus debug", .func = cmd_kbd },
        { .command = "tap", .help = "inject a tap: tap X Y [double]", .func = cmd_tap },
        { .command = "drag", .help = "inject a drag: drag X1 Y1 X2 Y2", .func = cmd_drag },
        { .command = "chord", .help = "send Ctrl+KEY to the window manager", .func = cmd_chord },
        { .command = "date", .help = "show or set the clock: date YYYY-MM-DD HH:MM [TZ]", .func = cmd_date },
        { .command = "keys", .help = "toggle keyboard event logging", .func = cmd_keys },
        { .command = "lua", .help = "run Lua: lua [-p none|all|gpio,...] [-m KB] CODE", .func = cmd_lua },
        { .command = "launch", .help = "start a Lua app: launch /data/apps/NAME", .func = cmd_launch },
        { .command = "tasks", .help = "task stacks: internal RAM or PSRAM, and headroom", .func = cmd_tasks },
        { .command = "meshcap", .help = "dump a Meshtastic node's frames: meshcap [SECONDS]", .func = cmd_meshcap },
        { .command = "putb", .help = "write a file in base64 pieces: putb PATH OFFSET DATA", .func = cmd_putb },
        { .command = "set", .help = "read or change a setting: set KEY [VALUE]", .func = cmd_set },
        { .command = "wifi", .help = "Wi-Fi: wifi [status|on|off|scan|list|join SSID|forget SSID|leave]", .func = cmd_wifi },
        { .command = "ls", .help = "list a folder: ls PATH", .func = cmd_ls },
        { .command = "open", .help = "open an app: open APP [ARG]", .func = cmd_open },
        { .command = "head", .help = "print a file's first lines: head PATH [LINES]", .func = cmd_head },
        { .command = "rm", .help = "delete a file or an empty folder: rm PATH", .func = cmd_rm },
        { .command = "elftest", .help = "load and run an app ELF once: elftest PATH [ARGS]", .func = cmd_elftest },
        { .command = "rec", .help = "data recorder: rec start [MS] [CH...] | rec stop | rec", .func = cmd_rec },
    };
    for (size_t i = 0; i < sizeof cmds / sizeof cmds[0]; i++) esp_console_cmd_register(&cmds[i]);
    t5_ui_sync(inj_create, NULL, 1000);
    esp_console_start_repl(repl);
}
