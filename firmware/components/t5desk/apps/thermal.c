// Thermal Camera: the backpack's MLX90640 (32 x 24) as a false-colour picture, smoothed up to
// window size. Hottest, coldest and centre readings, a spot you place with a tap, a colour scale,
// three palettes, automatic or fixed range, freeze, mirror and upside-down, and snapshots (a
// BMP of the picture and a CSV of the temperatures) to the card's Thermal folder.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "t5desk/app.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

#define TW PLAT_THERMAL_W
#define TH PLAT_THERMAL_H
#define IMG_W 256                       /* points: 8 per sensor pixel */
#define IMG_H 192
#define SCALE_H 8

enum { PAL_IRON, PAL_RAINBOW, PAL_GREY, PAL_N };
static const char *const PAL_NAMES[PAL_N] = { "Iron", "Rainbow", "Grey" };
static const uint32_t PAL_STOPS[PAL_N][8] = {
    { 0x000000, 0x20005a, 0x6a0096, 0xb4146e, 0xe6461e, 0xfa9600, 0xffdc3c, 0xffffff },
    { 0x14005a, 0x0028d2, 0x00a0e6, 0x00c864, 0x8cdc00, 0xffd200, 0xff6400, 0xd20000 },
    { 0x000000, 0x242424, 0x494949, 0x6d6d6d, 0x929292, 0xb6b6b6, 0xdbdbdb, 0xffffff },
};
enum { RNG_AUTO, RNG_ROOM, RNG_WIDE, RNG_N };
static const char *const RNG_NAMES[RNG_N] = { "Automatic", "15 to 40 \xc2\xb0""C", "0 to 100 \xc2\xb0""C" };

static PSRAM_BSS struct {
    wm_win_t *w;
    lv_obj_t *stage, *img, *scale, *lo, *hi, *v_max, *v_min, *v_mid, *v_spot, *status, *freeze, *cross, *spot_mark;
    lv_draw_buf_t *buf, *sbuf;
    lv_timer_t *tick;
    float raw[TW * TH], d[TW * TH], ta;     /* d: as shown (after mirror / upside down) */
    uint32_t seq, stamp_ms;
    int n_updates;
    float rate, lo_t, hi_t;
    int pal, rng, spot;                     /* spot: index into d, -1 none */
    bool frozen, mirror, flip, have;
    uint16_t lut[256];
    char saved[64];
    wm_item_t items[8];
    wm_menu_t menu;
} T;

static uint16_t rgb565(uint32_t c) { return (uint16_t)(((c >> 19) & 0x1f) << 11 | ((c >> 10) & 0x3f) << 5 | ((c >> 3) & 0x1f)); }
static void build_lut(void)
{
    const uint32_t *s = PAL_STOPS[T.pal];
    for (int i = 0; i < 256; i++) {
        float f = i / 255.f * 7;
        int k = (int)f;
        if (k > 6) k = 6;
        float u = f - k;
        uint32_t a = s[k], b = s[k + 1];
        int r = (int)(((a >> 16) & 255) * (1 - u) + ((b >> 16) & 255) * u);
        int g = (int)(((a >> 8) & 255) * (1 - u) + ((b >> 8) & 255) * u);
        int bl = (int)((a & 255) * (1 - u) + (b & 255) * u);
        T.lut[i] = rgb565((uint32_t)(r << 16 | g << 8 | bl));
    }
}
static void fmt_t(char *b, size_t n, float v) { snprintf(b, n, "%.1f \xc2\xb0""C", v); }

/* the colour scale under the picture, and its end labels */
static void paint_scale(void)
{
    if (!T.sbuf) return;
    int w = T.sbuf->header.w, h = T.sbuf->header.h;
    for (int y = 0; y < h; y++) {
        uint16_t *row = (uint16_t *)(T.sbuf->data + y * T.sbuf->header.stride);
        for (int x = 0; x < w; x++) row[x] = T.lut[x * 255 / LV_MAX(1, w - 1)];
    }
    lv_image_set_src(T.scale, T.sbuf);
    lv_obj_invalidate(T.scale);
    char b[24];
    fmt_t(b, sizeof b, T.lo_t); lv_label_set_text(T.lo, b);
    fmt_t(b, sizeof b, T.hi_t); lv_label_set_text(T.hi, b);
}

/* bilinear from 32 x 24 up to the picture's pixels, in palette steps */
static void render(void)
{
    if (!T.buf || !T.have) return;
    float mn = 1e9f, mx = -1e9f;
    for (int i = 0; i < TW * TH; i++) { if (T.d[i] < mn) mn = T.d[i]; if (T.d[i] > mx) mx = T.d[i]; }
    float lo, hi;
    if (T.rng == RNG_ROOM) { lo = 15; hi = 40; }
    else if (T.rng == RNG_WIDE) { lo = 0; hi = 100; }
    else {
        if (mx - mn < 3) { float c = (mx + mn) / 2; mn = c - 1.5f; mx = c + 1.5f; }
        bool first = T.lo_t == 0 && T.hi_t == 0;            /* ease toward the new range so it doesn't flicker */
        lo = first ? mn : T.lo_t + (mn - T.lo_t) * 0.35f;
        hi = first ? mx : T.hi_t + (mx - T.hi_t) * 0.35f;
    }
    T.lo_t = lo;
    T.hi_t = hi;
    static PSRAM_BSS uint8_t g[TW * TH];
    float k = 255.f / (hi - lo);
    for (int i = 0; i < TW * TH; i++) { float v = (T.d[i] - lo) * k; g[i] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }
    int W = T.buf->header.w, H = T.buf->header.h;
    static PSRAM_BSS int16_t x0[2048];
    static PSRAM_BSS uint8_t fx[2048];
    for (int x = 0; x < W && x < 2048; x++) {
        float s = (x + 0.5f) * TW / W - 0.5f;
        if (s < 0) s = 0;
        if (s > TW - 1) s = TW - 1;
        int i = (int)s;
        if (i > TW - 2) i = TW - 2;
        x0[x] = (int16_t)i;
        fx[x] = (uint8_t)((s - i) * 255);
    }
    for (int y = 0; y < H; y++) {
        float s = (y + 0.5f) * TH / H - 0.5f;
        if (s < 0) s = 0;
        if (s > TH - 1) s = TH - 1;
        int j = (int)s;
        if (j > TH - 2) j = TH - 2;
        int fy = (int)((s - j) * 255);
        const uint8_t *r0 = g + j * TW, *r1 = r0 + TW;
        uint16_t *dst = (uint16_t *)(T.buf->data + y * T.buf->header.stride);
        for (int x = 0; x < W; x++) {
            int i = x0[x], f = fx[x];
            int a = r0[i] * (255 - f) + r0[i + 1] * f, b = r1[i] * (255 - f) + r1[i + 1] * f;
            dst[x] = T.lut[(a * (255 - fy) + b * fy) / 65025];
        }
    }
    lv_image_set_src(T.img, T.buf);
    lv_obj_invalidate(T.img);
    paint_scale();
}

static void place_marks(void)
{
    int W = PT(IMG_W), H = PT(IMG_H);
    lv_obj_set_pos(T.cross, W / 2 - lv_obj_get_width(T.cross) / 2, H / 2 - lv_obj_get_height(T.cross) / 2);
    if (T.spot < 0) { lv_obj_add_flag(T.spot_mark, LV_OBJ_FLAG_HIDDEN); return; }
    int cx = (T.spot % TW) * W / TW + W / TW / 2, cy = (T.spot / TW) * H / TH + H / TH / 2;
    lv_obj_set_pos(T.spot_mark, cx - lv_obj_get_width(T.spot_mark) / 2, cy - lv_obj_get_height(T.spot_mark) / 2);
    lv_obj_remove_flag(T.spot_mark, LV_OBJ_FLAG_HIDDEN);
}

static void set_view(void);
static void readouts(void)
{
    set_view();
    char b[96];
    if (!T.have) {
        lv_label_set_text(T.v_max, "--"); lv_label_set_text(T.v_min, "--"); lv_label_set_text(T.v_mid, "--"); lv_label_set_text(T.v_spot, "--");
    } else {
        float mn = 1e9f, mx = -1e9f;
        for (int i = 0; i < TW * TH; i++) { if (T.d[i] < mn) mn = T.d[i]; if (T.d[i] > mx) mx = T.d[i]; }
        float mid = (T.d[11 * TW + 15] + T.d[11 * TW + 16] + T.d[12 * TW + 15] + T.d[12 * TW + 16]) / 4;
        fmt_t(b, sizeof b, mx); lv_label_set_text(T.v_max, b);
        fmt_t(b, sizeof b, mn); lv_label_set_text(T.v_min, b);
        fmt_t(b, sizeof b, mid); lv_label_set_text(T.v_mid, b);
        if (T.spot >= 0) { fmt_t(b, sizeof b, T.d[T.spot]); lv_label_set_text(T.v_spot, b); }
        else lv_label_set_text(T.v_spot, "tap the picture");
    }
    lv_obj_set_style_text_font(T.v_spot, ui_font(T.spot >= 0 && T.have ? T5F_VALUE : T5F_META), 0);
    if (!T.have) snprintf(b, sizeof b, "No thermal camera. Plug an MLX90640 into the backpack.");
    else if (T.saved[0]) snprintf(b, sizeof b, "Saved \"%s\"", T.saved);
    else if (T.frozen) snprintf(b, sizeof b, "Frozen \xc2\xb7 tap Resume to go live");
    else if (T.rate > 0) snprintf(b, sizeof b, "Sensor %.1f \xc2\xb0""C \xc2\xb7 %.0f updates a second", T.ta, T.rate);
    else snprintf(b, sizeof b, "Sensor %.1f \xc2\xb0""C", T.ta);
    lv_label_set_text(T.status, b);
    lv_label_set_text(lv_obj_get_child(T.freeze, 0), T.frozen ? "Resume" : "Freeze");
    if (T.have) lv_obj_remove_state(T.freeze, LV_STATE_DISABLED); else lv_obj_add_state(T.freeze, LV_STATE_DISABLED);
}

/* the sensor's picture, turned the way it's shown. Each pixel is eased toward its new value to
 * hide the sensor's noise (a few tenths of a degree, in a chess pattern), but a real change of
 * more than 1.5 degrees shows at once, so a moving hand doesn't smear. */
static void orient(bool smooth)
{
    for (int y = 0; y < TH; y++)
        for (int x = 0; x < TW; x++) {
            int sx = T.mirror ? TW - 1 - x : x, sy = T.flip ? TH - 1 - y : y;
            float v = T.raw[sy * TW + sx], *o = &T.d[y * TW + x];
            *o = smooth && fabsf(v - *o) < 1.5f ? *o * 0.55f + v * 0.45f : v;
        }
}

static void on_tick(lv_timer_t *t)
{
    (void)t;
    static PSRAM_BSS float tmp[TW * TH];
    float ta;
    uint32_t seq = plat_thermal_frame(tmp, &ta);
    uint32_t now = plat_ms();
    if (!seq) {
        if (T.have) { T.have = false; readouts(); }
        return;
    }
    if (seq != T.seq) {
        T.n_updates++;
        if (now - T.stamp_ms >= 2000) { T.rate = T.n_updates * 1000.f / (now - T.stamp_ms); T.n_updates = 0; T.stamp_ms = now; }
    }
    if (seq == T.seq || T.frozen) return;
    T.seq = seq;
    memcpy(T.raw, tmp, sizeof T.raw);
    T.ta = ta;
    orient(T.have);
    T.have = true;
    render();
    readouts();
}

static void on_tap(lv_event_t *e)
{
    (void)e;
    if (!T.have) return;
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    lv_area_t a;
    lv_obj_get_coords(T.img, &a);
    int w = lv_area_get_width(&a), h = lv_area_get_height(&a);
    if (w <= 0 || h <= 0) return;
    int x = (p.x - a.x1) * TW / w, y = (p.y - a.y1) * TH / h;
    if (x < 0 || y < 0 || x >= TW || y >= TH) return;
    T.spot = y * TW + x;
    T.saved[0] = 0;
    place_marks();
    readouts();
}

static void set_view(void)
{
    T.items[0].checked = T.mirror;
    T.items[1].checked = T.flip;
    T.items[3].disabled = T.spot < 0;
    T.items[5].disabled = !T.have;
}
static void act_mirror(void *a) { (void)a; T.mirror = !T.mirror; plat_setting_set("th_mirror", T.mirror); T.spot = -1; orient(false); render(); place_marks(); readouts(); set_view(); }
static void act_flip(void *a) { (void)a; T.flip = !T.flip; plat_setting_set("th_flip", T.flip); T.spot = -1; orient(false); render(); place_marks(); readouts(); set_view(); }
static void act_clear_spot(void *a) { (void)a; T.spot = -1; place_marks(); readouts(); set_view(); }

/* snapshot: the picture as a 24-bit BMP and the temperatures as CSV, side by side */
static void put16(FILE *f, uint16_t v) { fputc(v & 255, f); fputc(v >> 8, f); }
static void put32(FILE *f, uint32_t v) { put16(f, v & 0xffff); put16(f, v >> 16); }
static bool write_bmp(const char *real)
{
    FILE *f = fopen(real, "wb");
    if (!f) return false;
    int w = T.buf->header.w, h = T.buf->header.h, row = (w * 3 + 3) & ~3;
    fwrite("BM", 1, 2, f); put32(f, 54 + (uint32_t)row * h); put32(f, 0); put32(f, 54);
    put32(f, 40); put32(f, (uint32_t)w); put32(f, (uint32_t)h); put16(f, 1); put16(f, 24); put32(f, 0);
    put32(f, (uint32_t)row * h); put32(f, 2835); put32(f, 2835); put32(f, 0); put32(f, 0);
    static PSRAM_BSS uint8_t line[2048 * 3 + 4];
    for (int y = h - 1; y >= 0; y--) {                       /* bottom-up */
        const uint16_t *s = (const uint16_t *)(T.buf->data + y * T.buf->header.stride);
        memset(line, 0, (size_t)row);
        for (int x = 0; x < w && x < 2048; x++) {
            uint16_t p = s[x];
            line[3 * x] = (uint8_t)((p & 31) << 3 | (p & 31) >> 2);
            line[3 * x + 1] = (uint8_t)(((p >> 5) & 63) << 2 | ((p >> 5) & 63) >> 4);
            line[3 * x + 2] = (uint8_t)((p >> 11) << 3 | (p >> 11) >> 2);
        }
        fwrite(line, 1, (size_t)row, f);
    }
    return fclose(f) == 0;
}
static void act_save(void *a)
{
    (void)a;
    if (!T.have || !T.buf) return;
    const char *vol = plat_volume_present("/sd") ? "/sd/Thermal" : "/data/Thermal";
    char dir[200], stamp[40], vp[120], real[240];
    plat_path(vol, dir, sizeof dir);
    plat_mkdir(dir);
    time_t t = time(NULL);
    if (t > 1700000000) { struct tm tm; localtime_r(&t, &tm); strftime(stamp, sizeof stamp, "%Y-%m-%d %H%M%S", &tm); }
    else snprintf(stamp, sizeof stamp, "%lu", (unsigned long)(plat_ms() / 1000));
    snprintf(vp, sizeof vp, "%s/Thermal %s.bmp", vol, stamp);
    plat_path(vp, real, sizeof real);
    bool ok = write_bmp(real);
    snprintf(vp, sizeof vp, "%s/Thermal %s.csv", vol, stamp);
    plat_path(vp, real, sizeof real);
    FILE *f = ok ? fopen(real, "w") : NULL;
    if (f) {
        fprintf(f, "# MLX90640, degrees C, %d x %d as shown%s%s; sensor %.2f C\n", TW, TH, T.mirror ? ", mirrored" : "", T.flip ? ", upside down" : "", T.ta);
        for (int y = 0; y < TH; y++)
            for (int x = 0; x < TW; x++) {                   /* the sensor's own numbers (not the eased ones), turned as shown */
                int sx = T.mirror ? TW - 1 - x : x, sy = T.flip ? TH - 1 - y : y;
                fprintf(f, "%.2f%c", T.raw[sy * TW + sx], x == TW - 1 ? '\n' : ',');
            }
        ok = fclose(f) == 0;
    } else ok = false;
    if (!ok) {
        static const char *const btn[] = { "OK" };
        wm_alert_kind(WM_STOP, "The snapshot couldn't be saved.", "Check that the card isn't full or locked.", btn, 1, 0, NULL, NULL);
        return;
    }
    snprintf(T.saved, sizeof T.saved, "Thermal %s", stamp);
    plat_sound("click");
    readouts();
}
static void on_save(lv_event_t *e) { (void)e; act_save(NULL); }
static void on_freeze(lv_event_t *e) { (void)e; T.frozen = !T.frozen; T.saved[0] = 0; readouts(); }
static void on_pal(lv_event_t *e) { T.pal = ui_popup_get(lv_event_get_current_target_obj(e)); plat_setting_set("th_pal", T.pal); build_lut(); render(); }
static void on_rng(lv_event_t *e) { T.rng = ui_popup_get(lv_event_get_current_target_obj(e)); plat_setting_set("th_rng", T.rng); T.lo_t = T.hi_t = 0; render(); }
static void on_key(wm_win_t *w, uint32_t k, uint8_t mods) { (void)w; (void)mods; if (k == 's' || k == 'S') act_save(NULL); }
static void on_focus(wm_win_t *w) { (void)w; set_view(); }

static void closed(wm_win_t *w)
{
    (void)w;
    if (T.tick) lv_timer_delete(T.tick);
    lv_image_set_src(T.img, NULL);
    lv_image_set_src(T.scale, NULL);
    if (T.buf) lv_draw_buf_destroy(T.buf);
    if (T.sbuf) lv_draw_buf_destroy(T.sbuf);
    memset(&T, 0, sizeof T);
}

static lv_obj_t *reading(lv_obj_t *g, const char *name, lv_obj_t **val)
{
    lv_obj_t *r = lv_obj_create(g);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(r, LV_FLEX_FLOW_COLUMN, 0, 0);
    ui_label(r, name, T5F_LABEL, C_INK2);
    *val = ui_label(r, "--", T5F_VALUE, C_INK);
    return r;
}
static lv_obj_t *mark(lv_obj_t *parent, int size_pt, bool ring)
{
    lv_obj_t *m = lv_obj_create(parent);
    lv_obj_remove_style_all(m);
    lv_obj_set_size(m, PT(size_pt), PT(size_pt));
    lv_obj_add_flag(m, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_remove_flag(m, LV_OBJ_FLAG_CLICKABLE);
    if (ring) {
        lv_obj_set_style_border_width(m, LV_MAX(2, PT(1)), 0);
        lv_obj_set_style_border_color(m, lv_color_hex(C_HI), 0);
        lv_obj_set_style_outline_width(m, LV_MAX(1, ui_hair()), 0);
        lv_obj_set_style_outline_color(m, lv_color_hex(C_INK), 0);
    } else {                                                 /* a plus: two thin bars */
        for (int i = 0; i < 2; i++) {
            lv_obj_t *b = lv_obj_create(m);
            lv_obj_remove_style_all(b);
            lv_obj_set_style_bg_color(b, lv_color_hex(C_HI), 0);
            lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
            lv_obj_set_style_outline_width(b, LV_MAX(1, ui_hair()), 0);
            lv_obj_set_style_outline_color(b, lv_color_hex(C_INK), 0);
            if (i) lv_obj_set_size(b, LV_MAX(2, PT(1)), PT(size_pt)); else lv_obj_set_size(b, PT(size_pt), LV_MAX(2, PT(1)));
            lv_obj_center(b);
        }
    }
    return m;
}

static void thermal_open(const char *arg)
{
    (void)arg;
    if (T.w) { wm_focus(T.w); return; }
    T.pal = LV_CLAMP(0, plat_setting_get("th_pal", PAL_IRON), PAL_N - 1);
    T.rng = LV_CLAMP(0, plat_setting_get("th_rng", RNG_AUTO), RNG_N - 1);
    T.mirror = plat_setting_get("th_mirror", 0);
    T.flip = plat_setting_get("th_flip", 1);          /* upside down suits the backpack's mounting (Casey checked) */
    T.spot = -1;
    build_lut();
    int n = 0;
    T.items[n++] = (wm_item_t){ .label = "Mirror", .fn = act_mirror };
    T.items[n++] = (wm_item_t){ .label = "Upside Down", .fn = act_flip };
    T.items[n++] = (wm_item_t){ 0 };
    T.items[n++] = (wm_item_t){ .label = "Clear Spot", .fn = act_clear_spot };
    T.items[n++] = (wm_item_t){ 0 };
    T.items[n++] = (wm_item_t){ .label = "Save Snapshot", .shortcut = "Ctrl S", .fn = act_save };
    T.menu = (wm_menu_t){ "View", T.items, n };
    set_view();
    wm_win_cfg_t c = { .title = "Thermal Camera", .x = -1, .w = 446, .h = 290, .app_name = "Thermal Camera",
                       .menus = &T.menu, .menu_count = 1, .on_close = closed, .on_key = on_key, .on_focus = on_focus };
    T.w = wm_window(&c);
    lv_obj_t *b = wm_content(T.w);
    ui_flex(b, LV_FLEX_FLOW_COLUMN, 6, 8);
    lv_obj_t *top = lv_obj_create(b);
    lv_obj_remove_style_all(top);
    lv_obj_set_size(top, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(top, LV_FLEX_FLOW_ROW, 10, 0);

    /* left: the picture and its scale */
    lv_obj_t *left = lv_obj_create(top);
    lv_obj_remove_style_all(left);
    lv_obj_set_size(left, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    ui_flex(left, LV_FLEX_FLOW_COLUMN, 3, 0);
    T.stage = lv_obj_create(left);
    lv_obj_remove_style_all(T.stage);
    lv_obj_set_size(T.stage, PT(IMG_W) + 2 * ui_line(), PT(IMG_H) + 2 * ui_line());
    lv_obj_set_style_pad_all(T.stage, ui_line(), 0);
    lv_obj_set_style_bg_color(T.stage, lv_color_hex(0x101010), 0);
    lv_obj_set_style_bg_opa(T.stage, LV_OPA_COVER, 0);
    lv_obj_remove_flag(T.stage, LV_OBJ_FLAG_SCROLLABLE);
    ui_bevel(T.stage, true);
    T.img = lv_image_create(T.stage);
    lv_obj_set_size(T.img, PT(IMG_W), PT(IMG_H));
    lv_obj_add_flag(T.img, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(T.img, on_tap, LV_EVENT_PRESSED, NULL);
    wm_help(T.img, "Spot", "Tap anywhere on the picture to read that spot's temperature.");
    T.cross = mark(T.img, 12, false);
    T.spot_mark = mark(T.img, 10, true);
    T.buf = lv_draw_buf_create(PT(IMG_W), PT(IMG_H), LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
    if (T.buf) lv_draw_buf_clear(T.buf, NULL);
    T.scale = lv_image_create(left);
    lv_obj_set_size(T.scale, PT(IMG_W), PT(SCALE_H));
    ui_frame(T.scale, C_INK);
    T.sbuf = lv_draw_buf_create(PT(IMG_W), PT(SCALE_H), LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
    lv_obj_t *ends = lv_obj_create(left);
    lv_obj_remove_style_all(ends);
    lv_obj_set_size(ends, PT(IMG_W), LV_SIZE_CONTENT);
    ui_flex(ends, LV_FLEX_FLOW_ROW, 0, 0);
    lv_obj_set_flex_align(ends, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    T.lo = ui_label(ends, "", T5F_META, C_INK2);
    T.hi = ui_label(ends, "", T5F_META, C_INK2);

    /* right: readings and controls */
    lv_obj_t *right = lv_obj_create(top);
    lv_obj_remove_style_all(right);
    lv_obj_set_height(right, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(right, 1);
    ui_flex(right, LV_FLEX_FLOW_COLUMN, 6, 0);
    lv_obj_t *g = ui_group(right, "Readings", false);
    reading(g, "Hottest", &T.v_max);
    reading(g, "Coldest", &T.v_min);
    reading(g, "Centre", &T.v_mid);
    reading(g, "Spot", &T.v_spot);
    lv_obj_set_style_min_height(T.v_spot, lv_font_get_line_height(ui_font(T5F_VALUE)), 0);   /* hint or value: same height */
    wm_item_t pi[PAL_N], ri[RNG_N];
    for (int i = 0; i < PAL_N; i++) pi[i] = (wm_item_t){ .label = PAL_NAMES[i] };
    for (int i = 0; i < RNG_N; i++) ri[i] = (wm_item_t){ .label = RNG_NAMES[i] };
    lv_obj_t *pp = ui_popup(right, pi, PAL_N, T.pal, 140, on_pal, NULL);
    wm_help(pp, "Colours", "Iron and Rainbow make small differences easy to see; Grey is plain.");
    lv_obj_t *rp = ui_popup(right, ri, RNG_N, T.rng, 140, on_rng, NULL);
    wm_help(rp, "Range", "Automatic stretches the colours over what's in view; a fixed range keeps them comparable.");

    /* bottom: status and buttons */
    lv_obj_t *row = lv_obj_create(b);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(row, LV_FLEX_FLOW_ROW, 8, 0);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    T.status = ui_label(row, "", T5F_BODY, C_INK);
    lv_obj_set_flex_grow(T.status, 1);
    lv_label_set_long_mode(T.status, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_t *sv = ui_button(row, "Save", false, on_save, NULL);
    wm_help(sv, "Save", "Saves the picture (BMP) and every spot's temperature (CSV) to the card's Thermal folder.");
    T.freeze = ui_button(row, "Freeze", true, on_freeze, NULL);
    lv_obj_update_layout(b);
    place_marks();
    T.stamp_ms = plat_ms();
    T.tick = lv_timer_create(on_tick, 100, NULL);
    on_tick(NULL);
    readouts();
    paint_scale();
}

static const app_t THERMAL = { "thermal", "Thermal Camera", "thermal", thermal_open, APP_APPLICATION };
void app_thermal_register(void) { app_register(&THERMAL); }
