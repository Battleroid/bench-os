// Tab5 desktop simulator: renders the desktop headless at 1280 x 720 and runs a script.
//   t5sim SCRIPT OUTDIR
// Script lines (coordinates in screen pixels, like the device):
//   wait MS | tap X Y | press X Y | move X Y | release | drag X1 Y1 X2 Y2 [STEPS]
//   key NAME|CHAR [ctrl|shift|sym] | type TEXT | shot NAME | open APP_ID | scale 0|1|2
//   rec start [INTERVAL_MS] | rec stop   (data recorder; prints its status)
//   launch /data/apps/NAME (a Lua app) | dtap X Y | probe | icons (an icon sheet)
//   writefile PATH LINE|LINE|... (a file under sim/root) | rm PATH
//   # comment
#include <stdint.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lvgl.h"
#include "t5desk/app.h"
#include "t5desk/wm.h"
#include "t5desk/theme.h"
#include "t5desk/rec.h"
#include "t5desk/lrt.h"
#include "t5desk/plat.h"

#define W 1280
#define H 720

static uint16_t s_fb[W * H];
static volatile uint32_t s_ms;
static int s_px, s_py, s_pressed;
static uint32_t s_keys[256];
static int s_kh, s_kt;
const char *g_outdir = ".";

uint32_t sim_ms(void) { return s_ms; }
static uint32_t tick_cb(void) { return s_ms; }
static void flush_cb(lv_display_t *d, const lv_area_t *a, uint8_t *px) { (void)a; (void)px; lv_display_flush_ready(d); }
static void ptr_read(lv_indev_t *in, lv_indev_data_t *d)
{
    (void)in;
    d->point.x = s_px; d->point.y = s_py;
    d->state = s_pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}
static void key_read(lv_indev_t *in, lv_indev_data_t *d)
{
    (void)in;
    static uint32_t last; static int down;
    if (down) { d->key = last; d->state = LV_INDEV_STATE_RELEASED; down = 0; d->continue_reading = s_kh != s_kt; return; }
    if (s_kh != s_kt) { last = s_keys[s_kt]; s_kt = (s_kt + 1) & 255; d->key = last; d->state = LV_INDEV_STATE_PRESSED; down = 1; d->continue_reading = 1; return; }
    d->key = last; d->state = LV_INDEV_STATE_RELEASED;
}

void sim_ui_pump(void);
static void run_ms(int ms)
{
    /* simulated time, about 15x faster than real, with time for script threads to run */
    for (int t = 0; t < ms; t += 5) { s_ms += 5; sim_ui_pump(); lv_timer_handler(); usleep(300); }
}

/* ---- PNG writer (stored deflate blocks, no zlib) ---- */
static uint32_t crc_table[256];
static uint32_t crc(uint32_t c, const uint8_t *b, size_t n)
{
    if (!crc_table[1]) for (uint32_t i = 0; i < 256; i++) { uint32_t k = i; for (int j = 0; j < 8; j++) k = k & 1 ? 0xedb88320u ^ (k >> 1) : k >> 1; crc_table[i] = k; }
    c = ~c; for (size_t i = 0; i < n; i++) c = crc_table[(c ^ b[i]) & 255] ^ (c >> 8); return ~c;
}
static void be32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static void chunk(FILE *f, const char *t, const uint8_t *d, uint32_t n)
{
    uint8_t h[8]; be32(h, n); memcpy(h + 4, t, 4); fwrite(h, 1, 8, f); if (n) fwrite(d, 1, n, f);
    uint32_t c = crc(0, (const uint8_t *)t, 4); c = crc(c, d, n); be32(h, c); fwrite(h, 1, 4, f);
}
static void write_png(const char *path)
{
    size_t row = 1 + W * 3, raw_n = row * H;
    uint8_t *raw = malloc(raw_n);
    for (int y = 0; y < H; y++) {
        raw[y * row] = 0;
        for (int x = 0; x < W; x++) {
            uint16_t v = s_fb[y * W + x];
            uint8_t *p = raw + y * row + 1 + x * 3;
            p[0] = (v >> 11 & 31) * 255 / 31; p[1] = (v >> 5 & 63) * 255 / 63; p[2] = (v & 31) * 255 / 31;
        }
    }
    size_t nblk = (raw_n + 65534) / 65535, zn = 2 + raw_n + nblk * 5 + 4;
    uint8_t *z = malloc(zn), *q = z;
    *q++ = 0x78; *q++ = 0x01;
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < raw_n; i++) { a = (a + raw[i]) % 65521; b = (b + a) % 65521; }
    for (size_t off = 0; off < raw_n; off += 65535) {
        size_t n = raw_n - off < 65535 ? raw_n - off : 65535;
        *q++ = off + n >= raw_n; *q++ = n & 255; *q++ = n >> 8; *q++ = ~n & 255; *q++ = (~n >> 8) & 255;
        memcpy(q, raw + off, n); q += n;
    }
    be32(q, (b << 16) | a); q += 4;
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    uint8_t ih[13]; be32(ih, W); be32(ih + 4, H); ih[8] = 8; ih[9] = 2; ih[10] = ih[11] = ih[12] = 0;
    chunk(f, "IHDR", ih, 13); chunk(f, "IDAT", z, (uint32_t)(q - z)); chunk(f, "IEND", NULL, 0);
    fclose(f); free(raw); free(z);
    printf("shot %s\n", path);
}

static uint32_t keyname(const char *s)
{
    if (!strcmp(s, "enter")) return LV_KEY_ENTER;
    if (!strcmp(s, "esc")) return LV_KEY_ESC;
    if (!strcmp(s, "tab")) return LV_KEY_NEXT;
    if (!strcmp(s, "backspace")) return LV_KEY_BACKSPACE;
    if (!strcmp(s, "left")) return LV_KEY_LEFT;
    if (!strcmp(s, "right")) return LV_KEY_RIGHT;
    if (!strcmp(s, "up")) return LV_KEY_UP;
    if (!strcmp(s, "down")) return LV_KEY_DOWN;
    if (!strcmp(s, "space")) return ' ';
    return (uint8_t)s[0];
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: t5sim SCRIPT [OUTDIR]\n"); return 2; }
    if (argc > 2) g_outdir = argv[2];
    lv_init();
    lv_tick_set_cb(tick_cb);
    lv_display_t *d = lv_display_create(W, H);
    lv_display_set_color_format(d, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(d, s_fb, NULL, sizeof s_fb, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(d, flush_cb);
    lv_indev_t *p = lv_indev_create();
    lv_indev_set_type(p, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(p, ptr_read);
    lv_group_t *g = lv_group_create();
    lv_group_set_default(g);
    lv_indev_t *k = lv_indev_create();
    lv_indev_set_type(k, LV_INDEV_TYPE_KEYPAD);
    lv_indev_set_read_cb(k, key_read);
    lv_indev_set_group(k, g);

    extern void sim_sensors_start(void);
    sim_sensors_start();
    run_ms(120000);          /* two minutes of sensor history before the desktop starts */
    /* the startup screen would cover every script's first shots: only with T5SIM_STARTUP=1 */
    plat_setting_set("startup", getenv("T5SIM_STARTUP") ? 1 : 0);
    desk_start();
    run_ms(300);

    FILE *f = fopen(argv[1], "r");
    if (!f) { perror(argv[1]); return 1; }
    char line[512];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char cmd[32] = "", a[256] = "";
        int x1, y1, x2, y2, n = 12;
        if (sscanf(line, "%31s", cmd) != 1 || cmd[0] == '#') continue;
        const char *rest = line + strlen(cmd);
        while (*rest == ' ') rest++;
        if (!strcmp(cmd, "wait")) run_ms(atoi(rest));
        else if (!strcmp(cmd, "press") && sscanf(rest, "%d %d", &x1, &y1) == 2) { s_px = x1; s_py = y1; s_pressed = 1; run_ms(60); }
        else if (!strcmp(cmd, "move") && sscanf(rest, "%d %d", &x1, &y1) == 2) { s_px = x1; s_py = y1; run_ms(40); }
        else if (!strcmp(cmd, "release")) { s_pressed = 0; run_ms(60); }
        else if (!strcmp(cmd, "icons")) {          /* every icon on a sheet, 64 pt and 16 pt, with its name */
            int wm__icon_count(void); const char *wm__icon_name(int i);
            lv_obj_t *sh = lv_obj_create(lv_layer_sys());
            lv_obj_remove_style_all(sh);
            lv_obj_set_size(sh, W, H);
            lv_obj_set_style_bg_color(sh, lv_color_hex(0xdedede), 0);
            lv_obj_set_style_bg_opa(sh, LV_OPA_COVER, 0);
            for (int i = 0; i < wm__icon_count(); i++) {
                int x = (i % 10) * 128, y = (i / 10) * 120;
                lv_obj_t *ic = wm_icon(sh, wm__icon_name(i), 32);
                lv_obj_set_pos(ic, x + 32, y + 8);
                lv_obj_t *sm = wm_icon(sh, wm__icon_name(i), 8);
                lv_obj_set_pos(sm, x + 104, y + 8);
                lv_obj_t *l = lv_label_create(sh);
                lv_label_set_text(l, wm__icon_name(i));
                lv_obj_set_pos(l, x + 8, y + 80);
            }
            run_ms(300);
        }
        else if (!strcmp(cmd, "writefile")) {      /* writefile PATH LINE|LINE|...: a file under sim/root */
            char path[128] = "", r[256];
            const char *sp = strchr(rest, ' ');
            if (sp) {
                snprintf(path, sizeof path, "%.*s", (int)(sp - rest), rest);
                plat_path(path, r, sizeof r);
                char dir[256];
                snprintf(dir, sizeof dir, "%s", r);             /* plat_mkdir here takes the host path */
                char *sl = strrchr(dir, '/');
                if (sl) { *sl = 0; plat_mkdir(dir); }
                FILE *wf = fopen(r, "w");
                if (wf) { for (const char *c = sp + 1; *c; c++) fputc(*c == '|' ? '\n' : *c, wf); fputc('\n', wf); fclose(wf); }
            }
        }
        else if (!strcmp(cmd, "rm")) { char r[256]; plat_path(rest, r, sizeof r); if (remove(r) != 0) rmdir(r); }   /* a file, or an empty folder */
        else if (!strcmp(cmd, "tap") && sscanf(rest, "%d %d", &x1, &y1) == 2) {
            s_px = x1; s_py = y1; s_pressed = 1; run_ms(80); s_pressed = 0; run_ms(120);
        } else if (!strcmp(cmd, "dtap") && sscanf(rest, "%d %d", &x1, &y1) == 2) {
            s_px = x1; s_py = y1;
            for (int i = 0; i < 2; i++) { s_pressed = 1; run_ms(60); s_pressed = 0; run_ms(80); }
            run_ms(100);
        } else if (!strcmp(cmd, "drag") && sscanf(rest, "%d %d %d %d %d", &x1, &y1, &x2, &y2, &n) >= 4) {
            s_px = x1; s_py = y1; s_pressed = 1; run_ms(60);
            for (int i = 1; i <= n; i++) { s_px = x1 + (x2 - x1) * i / n; s_py = y1 + (y2 - y1) * i / n; run_ms(30); }
            s_pressed = 0; run_ms(120);
        } else if (!strcmp(cmd, "key") && sscanf(rest, "%255s", a) == 1) {
            uint32_t kc = keyname(a);
            uint8_t mods = strstr(rest, " ctrl") ? 0x04 : 0;
            if (strstr(rest, " shift") && kc >= 'a' && kc <= 'z') kc -= 32;
            bool nav = kc == LV_KEY_ESC || kc == LV_KEY_ENTER || kc == LV_KEY_UP || kc == LV_KEY_DOWN || kc == LV_KEY_LEFT || kc == LV_KEY_RIGHT;
            if (mods || (nav && wm_modal())) wm_key(kc, mods);       /* as the device's keyboard hook */
            else { s_keys[s_kh] = kc; s_kh = (s_kh + 1) & 255; }
            run_ms(80);
        } else if (!strcmp(cmd, "type")) {
            for (const char *c = rest; *c; c++) { s_keys[s_kh] = (uint8_t)*c; s_kh = (s_kh + 1) & 255; run_ms(40); }
            run_ms(100);
        } else if (!strcmp(cmd, "probe") && sscanf(rest, "%d %d", &x1, &y1) == 2) {
            lv_point_t pt = { x1, y1 };
            lv_obj_t *roots[] = { lv_layer_sys(), lv_layer_top(), lv_screen_active() };
            for (int r = 0; r < 3; r++) {
                lv_obj_t *o = lv_indev_search_obj(roots[r], &pt);
                printf("probe %d,%d root%d -> %p", x1, y1, r, (void *)o);
                for (lv_obj_t *q = o; q; q = lv_obj_get_parent(q)) {
                    lv_area_t a; lv_obj_get_coords(q, &a);
                    printf(" [%d,%d-%d,%d%s]", a.x1, a.y1, a.x2, a.y2,
                           lv_obj_has_flag(q, LV_OBJ_FLAG_CLICKABLE) ? " clk" : "");
                }
                printf("\n");
            }
        } else if (!strcmp(cmd, "rec")) {
            if (!strncmp(rest, "start", 5)) {
                rec_cfg_t c = { .n = 0, .interval_ms = (uint32_t)atoi(rest + 5) };
                printf("rec start -> %d\n", rec_start(&c));
            } else if (!strcmp(rest, "stop")) rec_stop();
            rec_status_t st;
            rec_status(&st);
            printf("rec %s %s rows=%u ch=%d bytes=%llu err=\"%s\"\n", st.active ? "on" : "off", st.path, (unsigned)st.rows, st.channels, (unsigned long long)st.bytes, st.error);
        } else if (!strcmp(cmd, "open")) {
            char id[64] = "";
            const char *argp = NULL;
            sscanf(rest, "%63s", id);
            const char *sp = strchr(rest, ' ');
            if (sp) argp = sp + 1;
            app_open(id, argp);
            run_ms(200);
        } else if (!strcmp(cmd, "launch")) {
            lrt_launch(rest);
            run_ms(300);
        } else if (!strcmp(cmd, "scale")) {
            int i = atoi(rest);
            plat_setting_set("scale", i);
            ui_set_scale(i);
            desk_restart();
            run_ms(300);
        }
        else if (!strcmp(cmd, "shot")) {
            char path[512];
            run_ms(50);
            lv_refr_now(d);
            snprintf(path, sizeof path, "%s/%s.png", g_outdir, rest);
            write_png(path);
        } else fprintf(stderr, "unknown: %s\n", line);
    }
    fclose(f);
    return 0;
}
