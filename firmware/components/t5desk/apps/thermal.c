// Thermal Camera: the backpack's MLX90640 (32 x 24) as a false-color picture, smoothed up to
// window size. Hottest, coldest and center readings, a spot you place with a tap, a color scale,
// three palettes, automatic or fixed range, freeze, mirror and upside-down, and snapshots (a
// BMP of the picture and a CSV of the temperatures) to the card's Thermal folder.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "t5desk/app.h"
#include "t5desk/gif.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"
#include "t5desk/tsdb.h"

#define TW PLAT_THERMAL_W
#define TH PLAT_THERMAL_H
#define IMG_W 256                       /* points: 8 per sensor pixel */
#define IMG_H 192
#define SCALE_H 8
#define MAXW 1024                       /* the picture's width in pixels, at most (512 at 2x) */

enum { PAL_IRON, PAL_RAINBOW, PAL_GREY, PAL_N };
static const char *const PAL_NAMES[PAL_N] = { "Iron", "Rainbow", "Gray" };
static const uint32_t PAL_STOPS[PAL_N][8] = {
    { 0x000000, 0x20005a, 0x6a0096, 0xb4146e, 0xe6461e, 0xfa9600, 0xffdc3c, 0xffffff },
    { 0x14005a, 0x0028d2, 0x00a0e6, 0x00c864, 0x8cdc00, 0xffd200, 0xff6400, 0xd20000 },
    { 0x000000, 0x242424, 0x494949, 0x6d6d6d, 0x929292, 0xb6b6b6, 0xdbdbdb, 0xffffff },
};
enum { RNG_AUTO, RNG_ROOM, RNG_WIDE, RNG_N };
static const char *const RNG_NAMES[RNG_N] = { "Automatic", "15 to 40 \xc2\xb0""C", "0 to 100 \xc2\xb0""C" };
static const char *const RNG_NAMES_F[RNG_N] = { "Automatic", "59 to 104 \xc2\xb0""F", "32 to 212 \xc2\xb0""F" };   /* the same ranges */

static PSRAM_BSS struct {
    wm_win_t *w;
    lv_obj_t *stage, *img, *scale, *lo, *hi, *v_max, *v_min, *v_mid, *v_spot, *status, *freeze, *cross, *spot_mark, *hot_mark, *cold_mark;
    lv_draw_buf_t *buf, *sbuf;
    lv_timer_t *tick;
    float raw[TW * TH], d[TW * TH], ta;     /* d: as shown (after mirror / upside down) */
    uint32_t seq, stamp_ms;
    int n_updates;
    float rate, lo_t, hi_t;
    int pal, rng, spot;                     /* spot: index into d, -1 none */
    bool frozen, mirror, flip, have, smooth, steady;   /* experimental: the doubled picture, the averaged one */
    uint16_t lut[256];
    uint8_t pal888[256][3];                 /* the same palette, for GIFs */
    char saved[64];
    wm_item_t items[8];
    wm_menu_t menu;
    int hz;                                 /* updates a second asked of the camera */
    lv_obj_t *rec;
    gif_t *gif;                             /* recording */
    uint32_t gif_start_ms, gif_last_ms, gif_frames;
    char gif_name[48];
} T;
static PSRAM_BSS uint8_t s_g[TW * TH];      /* the picture in palette steps, 32 x 24 */
#define GIF_W (TW * 5)                      /* 160 x 120 */
#define GIF_H (TH * 5)
#define GIF_MAX_S 60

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
        T.pal888[i][0] = (uint8_t)r; T.pal888[i][1] = (uint8_t)g; T.pal888[i][2] = (uint8_t)bl;
    }
}
static void fmt_t(char *b, size_t n, float v) { snprintf(b, n, "%.1f %s", tsdb_temp(v), tsdb_temp_unit()); }   /* Celsius in, the unit chosen out */

/* the color scale under the picture, and its end labels */
static void paint_scale(void)
{
    if (!T.sbuf) return;
    static int painted = -1;                  /* the bar only changes with the palette */
    if (painted != T.pal || lv_image_get_src(T.scale) != T.sbuf) {
        int w = T.sbuf->header.w, h = T.sbuf->header.h;
        for (int y = 0; y < h; y++) {
            uint16_t *row = (uint16_t *)(T.sbuf->data + y * T.sbuf->header.stride);
            for (int x = 0; x < w; x++) row[x] = T.lut[x * 255 / LV_MAX(1, w - 1)];
        }
        lv_image_set_src(T.scale, T.sbuf);
        lv_obj_invalidate(T.scale);
        painted = T.pal;
    }
    char b[24];                               /* labels: set only when the text changes */
    fmt_t(b, sizeof b, T.lo_t); if (strcmp(lv_label_get_text(T.lo), b)) lv_label_set_text(T.lo, b);
    fmt_t(b, sizeof b, T.hi_t); if (strcmp(lv_label_get_text(T.hi), b)) lv_label_set_text(T.hi, b);
}

/* The picture in palette steps (s_g), over the range shown. While a GIF records, the range
 * holds still so its colors keep one meaning from frame to frame. */
static void normalize(void)
{
    float mn = 1e9f, mx = -1e9f;
    for (int i = 0; i < TW * TH; i++) { if (T.d[i] < mn) mn = T.d[i]; if (T.d[i] > mx) mx = T.d[i]; }
    float lo, hi;
    if (T.rng == RNG_ROOM) { lo = 15; hi = 40; }
    else if (T.rng == RNG_WIDE) { lo = 0; hi = 100; }
    else if (T.gif && T.hi_t > T.lo_t) { lo = T.lo_t; hi = T.hi_t; }
    else {
        if (mx - mn < 3) { float c = (mx + mn) / 2; mn = c - 1.5f; mx = c + 1.5f; }
        bool first = T.lo_t == 0 && T.hi_t == 0;            /* ease toward the new range so it doesn't flicker */
        lo = first ? mn : T.lo_t + (mn - T.lo_t) * 0.35f;
        hi = first ? mx : T.hi_t + (mx - T.hi_t) * 0.35f;
    }
    T.lo_t = lo;
    T.hi_t = hi;
    float k = 255.f / (hi - lo);
    for (int i = 0; i < TW * TH; i++) { float v = (T.d[i] - lo) * k; s_g[i] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }
}

/* "Smoother Picture" (experimental): the 32 x 24 picture doubled to 64 x 48 with a Catmull-Rom
 * curve through each pixel and its neighbors, before the stretch below. It can't add detail the
 * sensor doesn't see, but round things come out round instead of as bilinear's diamonds. Two
 * separable passes, about 6,000 small sums: nothing next to drawing the picture. */
#define TW2 (TW * 2)
#define TH2 (TH * 2)
static PSRAM_BSS uint8_t s_g2[TW2 * TH2];
static float catmull(float p0, float p1, float p2, float p3, float t)
{
    return p1 + 0.5f * t * (p2 - p0 + t * (2 * p0 - 5 * p1 + 4 * p2 - p3 + t * (3 * (p1 - p2) + p3 - p0)));
}
static void doubled(void)
{
    static PSRAM_BSS float h[TH][TW2];
    for (int x = 0; x < TW2; x++) {
        float s = (x + 0.5f) / 2 - 0.5f;                           /* source x, at pixel centers */
        int i = (int)floorf(s);
        float t = s - i;
        int a = LV_CLAMP(0, i - 1, TW - 1), b = LV_CLAMP(0, i, TW - 1), c = LV_CLAMP(0, i + 1, TW - 1), d = LV_CLAMP(0, i + 2, TW - 1);
        for (int y = 0; y < TH; y++) {
            const uint8_t *r = s_g + y * TW;
            h[y][x] = catmull(r[a], r[b], r[c], r[d], t);
        }
    }
    for (int y = 0; y < TH2; y++) {
        float s = (y + 0.5f) / 2 - 0.5f;
        int j = (int)floorf(s);
        float t = s - j;
        int a = LV_CLAMP(0, j - 1, TH - 1), b = LV_CLAMP(0, j, TH - 1), c = LV_CLAMP(0, j + 1, TH - 1), d = LV_CLAMP(0, j + 2, TH - 1);
        for (int x = 0; x < TW2; x++) {
            float v = catmull(h[a][x], h[b][x], h[c][x], h[d][x], t);
            s_g2[y * TW2 + x] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v + 0.5f);   /* the curve can overshoot: kept in range */
        }
    }
}

/* Bilinear from the picture (32 x 24, or 64 x 48 doubled) up to W x H, separable: first stretch
 * each source row across the width (8.8 fixed point), then each output row is one blend of two
 * stretched rows, about a third of the work of blending four pixels for every output pixel. Out
 * to palette indices (idx, a GIF frame) or to screen colors (rgb, with its stride in bytes). */
static void stretch(int W, int H, uint8_t *idx, uint8_t *rgb, int stride)
{
    static PSRAM_BSS uint16_t hrow[TH2][MAXW];
    const uint8_t *g = s_g;
    int sw = TW, sh = TH;
    if (T.smooth) { doubled(); g = s_g2; sw = TW2; sh = TH2; }
    if (W > MAXW) W = MAXW;
    for (int x = 0; x < W; x++) {
        int s = ((2 * x + 1) * sw * 256 / W - 256) / 2;        /* source x in 1/256ths, pixel centers */
        if (s < 0) s = 0;
        if (s > (sw - 1) * 256) s = (sw - 1) * 256;
        int i = s >> 8, f = s & 255;
        if (i > sw - 2) { i = sw - 2; f = 256; }
        for (int r = 0; r < sh; r++) hrow[r][x] = (uint16_t)(g[r * sw + i] * (256 - f) + g[r * sw + i + 1] * f);
    }
    for (int y = 0; y < H; y++) {
        int s = ((2 * y + 1) * sh * 256 / H - 256) / 2;
        if (s < 0) s = 0;
        if (s > (sh - 1) * 256) s = (sh - 1) * 256;
        int j = s >> 8, fy = s & 255;
        if (j > sh - 2) { j = sh - 2; fy = 256; }
        const uint16_t *a = hrow[j], *b = hrow[j + 1];
        if (idx) { uint8_t *d = idx + y * W; for (int x = 0; x < W; x++) d[x] = (uint8_t)((a[x] * (256 - fy) + b[x] * fy) >> 16); }
        if (rgb) { uint16_t *d = (uint16_t *)(rgb + y * stride); for (int x = 0; x < W; x++) d[x] = T.lut[(a[x] * (256 - fy) + b[x] * fy) >> 16]; }
    }
}

static void render(void)
{
    if (!T.buf || !T.have) return;
    normalize();
    stretch(T.buf->header.w, T.buf->header.h, NULL, T.buf->data, (int)T.buf->header.stride);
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

/* the hottest and coldest pixels' rings, at that pixel's center (-1 hides) */
static void mark_at(lv_obj_t *m, int i)
{
    if (!m) return;
    if (i < 0) { lv_obj_add_flag(m, LV_OBJ_FLAG_HIDDEN); return; }
    int W = PT(IMG_W), H = PT(IMG_H);
    int cx = (i % TW) * W / TW + W / TW / 2, cy = (i / TW) * H / TH + H / TH / 2;
    int mw = lv_obj_get_width(m), mh = lv_obj_get_height(m);          /* kept whole inside the picture */
    lv_obj_set_pos(m, LV_CLAMP(0, cx - mw / 2, W - mw), LV_CLAMP(0, cy - mh / 2, H - mh));
    lv_obj_remove_flag(m, LV_OBJ_FLAG_HIDDEN);
}
static void set_view(void);
static void readouts(void)
{
    set_view();
    char b[96];
    if (!T.have) {
        mark_at(T.hot_mark, -1); mark_at(T.cold_mark, -1);
        lv_label_set_text(T.v_max, "--"); lv_label_set_text(T.v_min, "--"); lv_label_set_text(T.v_mid, "--"); lv_label_set_text(T.v_spot, "--");
    } else {
        float mn = 1e9f, mx = -1e9f;
        int imn = 0, imx = 0;
        for (int i = 0; i < TW * TH; i++) { if (T.d[i] < mn) { mn = T.d[i]; imn = i; } if (T.d[i] > mx) { mx = T.d[i]; imx = i; } }
        mark_at(T.hot_mark, imx);
        mark_at(T.cold_mark, imn);
        float mid = (T.d[11 * TW + 15] + T.d[11 * TW + 16] + T.d[12 * TW + 15] + T.d[12 * TW + 16]) / 4;
        fmt_t(b, sizeof b, mx); lv_label_set_text(T.v_max, b);
        fmt_t(b, sizeof b, mn); lv_label_set_text(T.v_min, b);
        fmt_t(b, sizeof b, mid); lv_label_set_text(T.v_mid, b);
        if (T.spot >= 0) { fmt_t(b, sizeof b, T.d[T.spot]); lv_label_set_text(T.v_spot, b); }
        else lv_label_set_text(T.v_spot, "tap the picture");
    }
    lv_obj_set_style_text_font(T.v_spot, ui_font(T.spot >= 0 && T.have ? T5F_VALUE : T5F_META), 0);
    bool limited = false;
    plat_thermal_rate(0, &limited);
    if (!T.have) snprintf(b, sizeof b, "No thermal camera. Plug an MLX90640 into the backpack.");
    else if (T.gif) snprintf(b, sizeof b, "Recording \xc2\xb7 %lu s \xc2\xb7 %lu frames", (unsigned long)((plat_ms() - T.gif_start_ms) / 1000), (unsigned long)T.gif_frames);
    else if (T.saved[0]) snprintf(b, sizeof b, "Saved \"%s\"", T.saved);
    else if (limited) snprintf(b, sizeof b, "The bus couldn't keep up: back to 8 Hz");
    else if (T.frozen) snprintf(b, sizeof b, "Frozen \xc2\xb7 tap Resume to go live");
    else if (T.rate > 0) snprintf(b, sizeof b, "Sensor %.1f %s \xc2\xb7 %.0f Hz", tsdb_temp(T.ta), tsdb_temp_unit(), T.rate);
    else snprintf(b, sizeof b, "Sensor %.1f %s", tsdb_temp(T.ta), tsdb_temp_unit());
    lv_label_set_text(T.status, b);
    lv_obj_set_style_text_color(T.status, lv_color_hex(T.gif ? C_DOWN : C_INK), 0);
    if (T.rec) { if (T.have) lv_obj_remove_state(T.rec, LV_STATE_DISABLED); else lv_obj_add_state(T.rec, LV_STATE_DISABLED); }
    lv_label_set_text(lv_obj_get_child(T.freeze, 0), T.frozen ? "Resume" : "Freeze");
    if (T.have) lv_obj_remove_state(T.freeze, LV_STATE_DISABLED); else lv_obj_add_state(T.freeze, LV_STATE_DISABLED);
}

/* the sensor's picture, turned the way it's shown. Each pixel is eased toward its new value to
 * hide the sensor's noise (a few tenths of a degree, in a chess pattern), but a real change of
 * more than 1.5 degrees shows at once, so a moving hand doesn't smear.
 * "Steady Picture" (experimental) goes further: each pixel shows the plain average of its last
 * pictures, up to about a second's worth (2 to 16), starting over at a real change. Still things
 * get much quieter; anything that moves is as sharp as before. Averaging faster readings wouldn't
 * do better than a slower rate (each faster reading is noisier), so it averages over time instead. */
static PSRAM_BSS uint8_t s_n[TW * TH];          /* Steady Picture: how many pictures each average holds */
static void orient(bool smooth)
{
    int keep = T.steady ? LV_CLAMP(2, T.hz, 16) : 0;
    for (int y = 0; y < TH; y++)
        for (int x = 0; x < TW; x++) {
            int sx = T.mirror ? TW - 1 - x : x, sy = T.flip ? TH - 1 - y : y, i = y * TW + x;
            float v = T.raw[sy * TW + sx], *o = &T.d[i];
            if (!smooth || fabsf(v - *o) >= 1.5f) { *o = v; s_n[i] = 1; }
            else if (keep) { if (s_n[i] < keep) s_n[i]++; *o += (v - *o) / s_n[i]; }
            else *o = *o * 0.55f + v * 0.45f;
        }
}

/* ---- recording an animated GIF: 160 x 120, every update, up to a minute ---------------------- */
static void gif_stop(bool keep)
{
    if (!T.gif) return;
    bool ok = gif_close(T.gif);
    T.gif = NULL;
    if (T.rec) lv_label_set_text(lv_obj_get_child(T.rec, 0), "Record");
    if (!keep) return;
    if (ok) { snprintf(T.saved, sizeof T.saved, "%s (%lu frames)", T.gif_name, (unsigned long)T.gif_frames); plat_sound("click"); }
    else {
        static const char *const btn[] = { "OK" };
        wm_alert_kind(WM_STOP, "The recording couldn't be saved.", "Check that the card isn't full or locked.", btn, 1, 0, NULL, NULL);
    }
}
static void gif_add(uint32_t now)
{
    static PSRAM_BSS uint8_t frame[GIF_W * GIF_H];
    stretch(GIF_W, GIF_H, frame, NULL, 0);
    /* each frame shows until the next: write it with the time since the last one */
    int cs = T.gif_frames ? (int)LV_CLAMP(2, (now - T.gif_last_ms + 5) / 10, 100) : 100 / LV_MAX(1, T.hz);
    T.gif_last_ms = now;
    if (!gif_frame(T.gif, frame, cs)) { gif_stop(true); return; }
    T.gif_frames++;
    if (now - T.gif_start_ms >= GIF_MAX_S * 1000u) gif_stop(true);
}
static void act_record(void *a)
{
    (void)a;
    if (T.gif) { gif_stop(true); readouts(); return; }
    if (!T.have) return;
    if (!plat_volume_present("/sd")) {
        static const char *const btn[] = { "OK" };
        wm_alert_kind(WM_NOTE, "Put a microSD card in first.", "Recordings go to the card's Thermal folder.", btn, 1, 0, NULL, NULL);
        return;
    }
    char dir[200], stamp[40], vp[120], real[240];
    plat_path("/sd/Thermal", dir, sizeof dir);
    plat_mkdir(dir);
    time_t t = time(NULL);
    if (t > 1700000000) { struct tm tm; localtime_r(&t, &tm); strftime(stamp, sizeof stamp, "%Y-%m-%d %H%M%S", &tm); }
    else snprintf(stamp, sizeof stamp, "%lu", (unsigned long)(plat_ms() / 1000));
    snprintf(T.gif_name, sizeof T.gif_name, "Thermal %s.gif", stamp);
    snprintf(vp, sizeof vp, "/sd/Thermal/%s", T.gif_name);
    plat_path(vp, real, sizeof real);
    T.gif = gif_open(real, GIF_W, GIF_H, (const uint8_t (*)[3])T.pal888);
    if (!T.gif) {
        static const char *const btn[] = { "OK" };
        wm_alert_kind(WM_STOP, "The recording couldn't start.", "The card may be full or locked.", btn, 1, 0, NULL, NULL);
        return;
    }
    T.gif_start_ms = T.gif_last_ms = plat_ms();
    T.gif_frames = 0;
    T.saved[0] = 0;
    T.frozen = false;
    lv_label_set_text(lv_obj_get_child(T.rec, 0), "Stop");
    plat_sound("record");
    readouts();
}
static void on_record(lv_event_t *e) { (void)e; act_record(NULL); }

/* the camera's speed: updates a second (the picture refreshes this often, when the screen can) */
static const int HZ[] = { 1, 2, 4, 8, 16, 32 };
static void set_hz(int hz)
{
    T.hz = plat_thermal_rate(hz, NULL);
    plat_setting_set("th_hz", T.hz);
    if (T.tick) lv_timer_set_period(T.tick, (uint32_t)LV_CLAMP(15, 1000 / (2 * T.hz), 100));   /* look twice per update */
    T.n_updates = 0;
    T.stamp_ms = plat_ms();
    T.rate = 0;
}
static void on_hz(lv_event_t *e) { set_hz(HZ[ui_popup_get(lv_event_get_current_target_obj(e))]); }

static void on_tick(lv_timer_t *t)
{
    (void)t;
    bool showing = !T.w || wm_showing(T.w);
    if (!showing && !T.gif) return;            /* collapsed or hidden, not recording: no work at all */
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
    if (showing) { render(); readouts(); } else normalize();
    if (T.gif) gif_add(now);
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
    T.items[2].checked = T.smooth;
    T.items[3].checked = T.steady;
    T.items[5].disabled = T.spot < 0;
    T.items[7].disabled = !T.have;
}
static void act_mirror(void *a) { (void)a; T.mirror = !T.mirror; plat_setting_set("th_mirror", T.mirror); T.spot = -1; orient(false); render(); place_marks(); readouts(); set_view(); }
static void act_flip(void *a) { (void)a; T.flip = !T.flip; plat_setting_set("th_flip", T.flip); T.spot = -1; orient(false); render(); place_marks(); readouts(); set_view(); }
static void act_smooth(void *a) { (void)a; T.smooth = !T.smooth; plat_setting_set("th_smooth", T.smooth); render(); set_view(); }
static void act_steady(void *a) { (void)a; T.steady = !T.steady; plat_setting_set("th_steady", T.steady); set_view(); }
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
static void on_key(wm_win_t *w, uint32_t k, uint8_t mods) { (void)w; (void)mods; if (k == 's' || k == 'S') act_save(NULL); else if (k == 'r' || k == 'R') act_record(NULL); }
static void on_focus(wm_win_t *w) { (void)w; set_view(); }

static void closed(wm_win_t *w)
{
    (void)w;
    gif_stop(true);                             /* closing finishes a recording, it doesn't lose it */
    if (T.tick) lv_timer_delete(T.tick);
    lv_image_set_src(T.img, NULL);
    lv_image_set_src(T.scale, NULL);
    if (T.buf) lv_draw_buf_destroy(T.buf);
    if (T.sbuf) lv_draw_buf_destroy(T.sbuf);
    memset(&T, 0, sizeof T);
}

static lv_obj_t *reading(lv_obj_t *g, const char *name, lv_obj_t **val)
{
    /* one row each: the name at the left, the value at the right (compact enough to fit under the
     * menu bar, with room for the value in any of the font sets) */
    lv_obj_t *r = lv_obj_create(g);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(r, LV_FLEX_FLOW_ROW, 6, 0);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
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
    T.mirror = plat_setting_get("th_mirror", 1);
    T.flip = plat_setting_get("th_flip", 1);          /* upside down suits the backpack's mounting (Casey checked) */
    T.smooth = plat_setting_get("th_smooth", 0) == 1;
    T.steady = plat_setting_get("th_steady", 0) == 1;
    T.spot = -1;
    build_lut();
    int n = 0;
    T.items[n++] = (wm_item_t){ .label = "Mirror", .fn = act_mirror };
    T.items[n++] = (wm_item_t){ .label = "Upside Down", .fn = act_flip };
    T.items[n++] = (wm_item_t){ .label = "Smoother Picture (Experimental)", .fn = act_smooth };
    T.items[n++] = (wm_item_t){ .label = "Steady Picture (Experimental)", .fn = act_steady };
    T.items[n++] = (wm_item_t){ 0 };
    T.items[n++] = (wm_item_t){ .label = "Clear Spot", .fn = act_clear_spot };
    T.items[n++] = (wm_item_t){ 0 };
    T.items[n++] = (wm_item_t){ .label = "Save Snapshot", .shortcut = "Ctrl S", .fn = act_save };
    T.menu = (wm_menu_t){ "View", T.items, n };
    set_view();
    wm_win_cfg_t c = { .title = "Thermal Camera", .x = -1, .w = 460, .h = 290, .app_name = "Thermal Camera",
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
    for (int k = 0; k < 2; k++) {                         /* hottest (red) and coldest (blue) rings */
        lv_obj_t *m = mark(T.img, 12, true);
        lv_obj_set_style_radius(m, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_color(m, lv_color_hex(k ? C_S1 : C_DOWN), 0);
        lv_obj_set_style_outline_color(m, lv_color_hex(C_HI), 0);
        lv_obj_add_flag(m, LV_OBJ_FLAG_HIDDEN);
        if (k) T.cold_mark = m; else T.hot_mark = m;
    }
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
    lv_obj_set_style_text_color(T.v_max, lv_color_hex(C_DOWN), 0);   /* match their rings on the picture */
    lv_obj_set_style_text_color(T.v_min, lv_color_hex(C_S1), 0);
    reading(g, "Center", &T.v_mid);
    reading(g, "Spot", &T.v_spot);
    lv_obj_set_style_min_height(T.v_spot, lv_font_get_line_height(ui_font(T5F_VALUE)), 0);   /* hint or value: same height */
    wm_item_t pi[PAL_N], ri[RNG_N];
    for (int i = 0; i < PAL_N; i++) pi[i] = (wm_item_t){ .label = PAL_NAMES[i] };
    for (int i = 0; i < RNG_N; i++) ri[i] = (wm_item_t){ .label = tsdb_fahrenheit() ? RNG_NAMES_F[i] : RNG_NAMES[i] };
    lv_obj_t *pp = ui_popup(right, pi, PAL_N, T.pal, 140, on_pal, NULL);
    wm_help(pp, "Colors", "Iron and Rainbow make small differences easy to see; Gray is plain.");
    lv_obj_t *rp = ui_popup(right, ri, RNG_N, T.rng, 140, on_rng, NULL);
    wm_help(rp, "Range", "Automatic stretches the colors over what's in view; a fixed range keeps them comparable.");
    wm_item_t hi_[6];
    static const char *const HZ_NAMES[6] = { "1 Hz", "2 Hz", "4 Hz", "8 Hz", "16 Hz", "32 Hz" };
    int hsel = 2;
    T.hz = plat_thermal_rate(0, NULL);
    for (int i = 0; i < 6; i++) { hi_[i] = (wm_item_t){ .label = HZ_NAMES[i] }; if (HZ[i] == T.hz) hsel = i; }
    lv_obj_t *hp = ui_popup(right, hi_, 6, hsel, 140, on_hz, NULL);
    wm_help(hp, "Refresh rate", "How often the camera updates. Faster shows movement better but is noisier; 16 and 32 Hz run the bus at 1 MHz.");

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
    T.rec = ui_button(row, "Record", false, on_record, NULL);
    wm_help(T.rec, "Record", "Records an animated GIF of the picture (up to a minute) to the card's Thermal folder.");
    T.freeze = ui_button(row, "Freeze", true, on_freeze, NULL);
    lv_obj_update_layout(b);
    place_marks();
    T.stamp_ms = plat_ms();
    T.tick = lv_timer_create(on_tick, 100, NULL);
    set_hz(T.hz);
    wm_fit_height(T.w);
    on_tick(NULL);
    readouts();
    paint_scale();
}

static const app_t THERMAL = { "thermal", "Thermal Camera", "thermal", thermal_open, APP_APPLICATION };
void app_thermal_register(void) { app_register(&THERMAL); }
