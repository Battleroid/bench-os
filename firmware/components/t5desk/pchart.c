// pchart: line, bar, histogram, gauge and stat charts over tsdb channels. Portable (LVGL).
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "t5desk/pchart.h"
#include "t5desk/alerts.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/tsdb.h"

const char *const PC_TYPE_NAMES[PC_TYPES] = { "Line", "Bars", "Histogram", "Gauge", "Stat" };
const uint32_t PC_SERIES_COLORS[PC_MAX_SERIES] = { C_S1, C_S2, C_S3, C_S4 };

#define MAXPTS 320

typedef struct {
    pc_cfg_t cfg;
    lv_obj_t *box, *eyebrow, *plot;
    lv_timer_t *timer;
    int link;
    bool cross;
    int cross_x;          /* px within the plot */
    uint32_t drawn_ms;    /* last timed repaint */
    lv_obj_t *canvas;     /* the chart's picture: drawn when its data or settings change, shown as is otherwise */
    lv_draw_buf_t *cbuf;
    bool dirty;
    uint32_t link_gen;
} pc_t;

static PSRAM_BSS tsdb_pt_t s_pts[MAXPTS];
static uint32_t s_link_t[8];
static bool s_link_on[8];
static uint32_t s_link_gen[8];          /* a linked crosshair moved: the group's other charts redraw */

static void fmt_val(char *b, size_t n, float v, int dec, const char *unit)
{
    if (isnan(v)) { snprintf(b, n, "\xe2\x80\x94"); return; }
    snprintf(b, n, "%.*f%s%s", dec, v, unit && *unit ? " " : "", unit ? unit : "");
}

static void text(lv_layer_t *layer, const char *s, int x, int y, int role, uint32_t color, lv_text_align_t align, int w)
{
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.text = s;
    d.font = ui_font(role);
    d.color = lv_color_hex(color);
    d.align = align;
    d.text_local = 1;
    int h = lv_font_get_line_height(d.font);
    lv_area_t a = { x, y, x + (w > 0 ? w : PT(200)) - 1, y + h - 1 };
    if (align == LV_TEXT_ALIGN_RIGHT) { a.x1 = x - (w > 0 ? w : PT(200)); a.x2 = x; }
    if (align == LV_TEXT_ALIGN_CENTER) { int ww = w > 0 ? w : PT(200); a.x1 = x - ww / 2; a.x2 = x + ww / 2; }
    lv_draw_label(layer, &d, &a);
}

static void hline(lv_layer_t *layer, int x1, int x2, int y, uint32_t c, int w)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = lv_color_hex(c);
    d.width = w;
    d.p1 = (lv_point_precise_t){ x1, y };
    d.p2 = (lv_point_precise_t){ x2, y };
    lv_draw_line(layer, &d);
}

static void fill(lv_layer_t *layer, int x1, int y1, int x2, int y2, uint32_t c, lv_opa_t opa)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(c);
    d.bg_opa = opa;
    lv_area_t a = { x1, y1, x2, y2 };
    lv_draw_rect(layer, &d, &a);
}

static void span_label(char *b, size_t n, uint32_t s)
{
    if (s >= 86400) snprintf(b, n, "-%lud", (unsigned long)(s / 86400));
    else if (s >= 3600) snprintf(b, n, "-%luh", (unsigned long)(s / 3600));
    else if (s >= 60) snprintf(b, n, "-%lum", (unsigned long)(s / 60));
    else snprintf(b, n, "-%lus", (unsigned long)s);
}

/* ---- line ---------------------------------------------------------------------------- */
/* Round a range out to tidy ticks (1, 2 or 5 x 10^n) about n_want apart: what a person would
 * write on an axis. Returns the step; *dec is the decimals it needs. */
static float nice_range(float *lo, float *hi, int n_want, int *dec)
{
    float raw = (*hi - *lo) / (float)n_want;
    if (!(raw > 0)) raw = 1;
    float mag = powf(10.f, floorf(log10f(raw))), f = raw / mag;
    float step = (f < 1.5f ? 1.f : f < 3.5f ? 2.f : f < 7.5f ? 5.f : 10.f) * mag;
    *lo = floorf(*lo / step) * step;
    *hi = ceilf(*hi / step) * step;
    if (*hi - *lo < step) *hi = *lo + step;
    int d = (int)ceilf(-log10f(step) - 1e-4f);
    *dec = LV_CLAMP(0, d, 4);
    return step;
}

static void draw_line(pc_t *p, lv_layer_t *layer, lv_area_t *a)
{
    uint32_t now = plat_ms(), span = p->cfg.window_s * 1000, from = now > span ? now - span : 0;
    int L = a->x1 + PT(34), R = a->x2 - PT(6), T = a->y1 + PT(6), B = a->y2 - PT(14);
    if (R - L < PT(20) || B - T < PT(16)) return;
    /* y range over all series */
    float lo = INFINITY, hi = -INFINITY;
    int chs[PC_MAX_SERIES], npts[PC_MAX_SERIES];
    static PSRAM_BSS tsdb_pt_t pts[PC_MAX_SERIES][MAXPTS / 2];
    int maxp = LV_MIN(MAXPTS / 2, (R - L) / PT(2));
    for (int s = 0; s < p->cfg.ns; s++) {
        chs[s] = tsdb_find(p->cfg.ch[s]);
        npts[s] = tsdb_query(chs[s], from, now, maxp, pts[s]);
        for (int i = 0; i < npts[s]; i++) { lo = fminf(lo, pts[s][i].min); hi = fmaxf(hi, pts[s][i].max); }
    }
    alert_t al[PC_MAX_SERIES];                                /* alert thresholds: shown, and kept in view */
    bool has_al[PC_MAX_SERIES];
    for (int s = 0; s < p->cfg.ns; s++) {
        has_al[s] = alert_get(p->cfg.ch[s], &al[s]);
        if (!has_al[s] || !isfinite(lo)) continue;
        if (al[s].has_above) { lo = fminf(lo, al[s].above); hi = fmaxf(hi, al[s].above); }
        if (al[s].has_below) { lo = fminf(lo, al[s].below); hi = fmaxf(hi, al[s].below); }
    }
    if (p->cfg.fixed_y) { lo = p->cfg.ymin; hi = p->cfg.ymax; }
    if (!isfinite(lo)) { text(layer, "waiting for data", (L + R) / 2, (T + B) / 2 - PT(6), T5F_LABEL, C_INK2, LV_TEXT_ALIGN_CENTER, R - L); return; }
    if (hi - lo < 1e-3f) { lo -= 0.5f; hi += 0.5f; }
    tsdb_info_t info0;
    if (!tsdb_info(chs[0], &info0)) memset(&info0, 0, sizeof info0);
    int dec = 0;
    float step = nice_range(&lo, &hi, 3, &dec);             /* tidy ticks: 27.0, 27.5, 28.0... */
    char b[32];
    for (float v = lo; v <= hi + step * 0.01f; v += step) {
        int y = B - (int)((B - T) * (v - lo) / (hi - lo));
        hline(layer, L, R, y, C_GRID, ui_hair());
        snprintf(b, sizeof b, "%.*f", dec, v);
        text(layer, b, L - PT(4), y - PT(6), T5F_LABEL, C_INK2, LV_TEXT_ALIGN_RIGHT, PT(40));
    }
    span_label(b, sizeof b, p->cfg.window_s);
    text(layer, b, L, B + PT(2), T5F_LABEL, C_INK2, LV_TEXT_ALIGN_LEFT, PT(40));
    text(layer, "now", R, B + PT(2), T5F_LABEL, C_INK2, LV_TEXT_ALIGN_RIGHT, PT(40));
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    for (int s = 0; s < p->cfg.ns; s++) {                    /* thresholds: red dashes across the plot */
        if (!has_al[s]) continue;
        for (int k = 0; k < 2; k++) {
            if (!(k ? al[s].has_below : al[s].has_above)) continue;
            float v = k ? al[s].below : al[s].above;
            if (v < lo || v > hi) continue;
            float y = B - (B - T) * (v - lo) / (hi - lo);
            d.color = lv_color_hex(C_DOWN);
            d.width = LV_MAX(1, ui_hair());
            d.dash_width = PT(4); d.dash_gap = PT(3);
            d.p1 = (lv_point_precise_t){ L, y }; d.p2 = (lv_point_precise_t){ R, y };
            lv_draw_line(layer, &d);
        }
    }
    d.width = PT(2) + 1;
    d.round_start = d.round_end = 1;
    for (int s = p->cfg.ns - 1; s >= 0; s--) {
        d.color = lv_color_hex(PC_SERIES_COLORS[s]);
        d.dash_width = s == 2 ? PT(4) : 0;
        d.dash_gap = s == 2 ? PT(3) : 0;
        for (int i = 0; i < npts[s]; i++) {
            float x = R - (float)(R - L) * (float)(now - pts[s][i].t) / span;   /* window ends at now */
            float y = B - (B - T) * (pts[s][i].avg - lo) / (hi - lo);
            /* min/max envelope when downsampled */
            if (pts[s][i].max - pts[s][i].min > (hi - lo) * 0.02f && s == 0) {
                float y1 = B - (B - T) * (pts[s][i].max - lo) / (hi - lo), y2 = B - (B - T) * (pts[s][i].min - lo) / (hi - lo);
                fill(layer, (int)x - ui_hair(), (int)y1, (int)x + ui_hair(), (int)y2, PC_SERIES_COLORS[s], LV_OPA_30);
            }
            if (i) {
                float v = pts[s][i].avg;                      /* past an alert's threshold: that stretch in red */
                bool past = has_al[s] && ((al[s].has_above && v > al[s].above) || (al[s].has_below && v < al[s].below));
                d.color = lv_color_hex(past ? C_DOWN : PC_SERIES_COLORS[s]);
                d.p2 = (lv_point_precise_t){ x, y };
                lv_draw_line(layer, &d);
            }
            d.p1 = (lv_point_precise_t){ x, y };
        }
    }
    /* crosshair + tooltip (own or linked) */
    uint32_t ct = 0;
    bool show = false;
    if (p->cross) { float f = (float)(R - a->x1 - p->cross_x) / (R - L); ct = now - (uint32_t)(LV_CLAMP(0.f, f, 1.f) * span); show = true; }
    else if (p->link && s_link_on[p->link]) { ct = s_link_t[p->link]; show = ct >= from; }
    if (show && npts[0]) {
        if (p->cross && p->link) { s_link_t[p->link] = ct; s_link_on[p->link] = true; }
        int best = 0;
        for (int i = 1; i < npts[0]; i++) if (labs((long)pts[0][i].t - (long)ct) < labs((long)pts[0][best].t - (long)ct)) best = i;
        float x = R - (float)(R - L) * (float)(now - pts[0][best].t) / span;
        float y = B - (B - T) * (pts[0][best].avg - lo) / (hi - lo);
        lv_draw_line_dsc_t cl;
        lv_draw_line_dsc_init(&cl);
        cl.color = lv_color_hex(C_INK);
        cl.width = ui_hair();
        cl.p1 = (lv_point_precise_t){ x, T };
        cl.p2 = (lv_point_precise_t){ x, B };
        lv_draw_line(layer, &cl);
        lv_draw_rect_dsc_t dot;
        lv_draw_rect_dsc_init(&dot);
        dot.bg_color = lv_color_hex(PC_SERIES_COLORS[0]);
        dot.radius = LV_RADIUS_CIRCLE;
        dot.border_color = lv_color_hex(C_WELL);
        dot.border_width = PT(2);
        lv_area_t da = { (int)x - PT(5), (int)y - PT(5), (int)x + PT(5), (int)y + PT(5) };
        lv_draw_rect(layer, &dot, &da);
        int tw = PT(110), th = PT(32), tx = x + PT(8) + tw > R ? (int)x - PT(8) - tw : (int)x + PT(8);
        int ty = LV_CLAMP(T, (int)y - th - PT(6), B - th);
        lv_draw_rect_dsc_t tip;
        lv_draw_rect_dsc_init(&tip);
        tip.bg_color = lv_color_hex(C_NOTE);
        tip.border_color = lv_color_hex(C_INK);
        tip.border_width = ui_hair();
        lv_area_t ta = { tx, ty, tx + tw, ty + th };
        lv_draw_rect(layer, &tip, &ta);
        uint32_t ago = (now - pts[0][best].t) / 1000;
        if (ago < 2) snprintf(b, sizeof b, "now \xc2\xb7 %s", info0.name);
        else if (ago < 120) snprintf(b, sizeof b, "-%lus \xc2\xb7 %s", (unsigned long)ago, info0.name);
        else snprintf(b, sizeof b, "-%lum \xc2\xb7 %s", (unsigned long)(ago / 60), info0.name);
        text(layer, b, tx + PT(5), ty + PT(2), T5F_LABEL, C_INK, LV_TEXT_ALIGN_LEFT, tw - PT(8));
        fmt_val(b, sizeof b, pts[0][best].avg, info0.decimals, info0.unit);
        text(layer, b, tx + PT(5), ty + PT(15), T5F_META, C_INK, LV_TEXT_ALIGN_LEFT, tw - PT(8));
    }
}

/* ---- bars: averages over equal slices of the window ------------------------------------- */
static void draw_bars(pc_t *p, lv_layer_t *layer, lv_area_t *a)
{
    uint32_t now = plat_ms(), span = p->cfg.window_s * 1000;
    int ch = tsdb_find(p->cfg.ch[0]);
    int L = a->x1 + PT(34), R = a->x2 - PT(6), T = a->y1 + PT(6), B = a->y2 - PT(14);
    const int NB = 12;
    float v[NB];
    float hi = 0, lo = 0;   /* bars grow from zero */
    bool any = false;
    for (int i = 0; i < NB; i++) {
        float avg;
        int64_t s0 = (int64_t)now - span + (int64_t)span * i / NB, s1 = (int64_t)now - span + (int64_t)span * (i + 1) / NB;   /* slices end at now */
        v[i] = s1 > 0 && tsdb_stats(ch, (uint32_t)LV_MAX(s0, 0), (uint32_t)s1, NULL, NULL, &avg) ? avg : NAN;
        if (!isnan(v[i])) { hi = fmaxf(hi, v[i]); lo = fminf(lo, v[i]); any = true; }
    }
    if (!any) { text(layer, "waiting for data", (L + R) / 2, (T + B) / 2, T5F_LABEL, C_INK2, LV_TEXT_ALIGN_CENTER, R - L); return; }
    if (p->cfg.fixed_y) { lo = p->cfg.ymin; hi = p->cfg.ymax; }
    if (hi <= lo) hi = lo + 1;
    if (lo > 0) lo = 0;                                       /* bars stand on zero */
    if (hi < 0) hi = 0;
    int dec = 0;
    float step = nice_range(&lo, &hi, 2, &dec);
    char b[24];
    for (float tv = lo; tv <= hi + step * 0.01f; tv += step) {
        int y = B - (int)((B - T) * (tv - lo) / (hi - lo));
        hline(layer, L, R, y, C_GRID, ui_hair());
        snprintf(b, sizeof b, "%.*f", dec, tv);
        text(layer, b, L - PT(4), y - PT(6), T5F_LABEL, C_INK2, LV_TEXT_ALIGN_RIGHT, PT(40));
    }
    int slot = (R - L) / NB, bw = LV_MIN(PT(24), slot * 6 / 10);
    for (int i = 0; i < NB; i++) {
        if (isnan(v[i])) continue;
        int x = L + slot * i + (slot - bw) / 2, y = B - (int)((B - T) * (v[i] - lo) / (hi - lo));
        int y0 = B - (int)((B - T) * (0 - lo) / (hi - lo));
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.bg_color = lv_color_hex(i == NB - 1 ? C_S1 : 0x8a8a8a);
        d.border_color = lv_color_hex(C_INK);
        d.border_width = ui_hair();
        lv_area_t r = { x, LV_MIN(y, y0), x + bw, LV_MAX(y, y0) };
        lv_draw_rect(layer, &d, &r);
    }
    span_label(b, sizeof b, p->cfg.window_s);
    text(layer, b, L, B + PT(2), T5F_LABEL, C_INK2, LV_TEXT_ALIGN_LEFT, PT(40));
    text(layer, "now", R, B + PT(2), T5F_LABEL, C_INK2, LV_TEXT_ALIGN_RIGHT, PT(40));
}

/* ---- histogram of the window's values ----------------------------------------------------- */
static void draw_hist(pc_t *p, lv_layer_t *layer, lv_area_t *a)
{
    uint32_t now = plat_ms(), span = p->cfg.window_s * 1000, from = now > span ? now - span : 0;
    int ch = tsdb_find(p->cfg.ch[0]);
    int n = tsdb_query(ch, from, now, MAXPTS, s_pts);
    int L = a->x1 + PT(8), R = a->x2 - PT(8), T = a->y1 + PT(6), B = a->y2 - PT(14);
    if (!n) { text(layer, "waiting for data", (L + R) / 2, (T + B) / 2, T5F_LABEL, C_INK2, LV_TEXT_ALIGN_CENTER, R - L); return; }
    float lo = INFINITY, hi = -INFINITY;
    for (int i = 0; i < n; i++) { lo = fminf(lo, s_pts[i].avg); hi = fmaxf(hi, s_pts[i].avg); }
    if (hi - lo < 1e-3f) { lo -= 0.5f; hi += 0.5f; }
    const int NB = 14;
    int bins[NB];
    memset(bins, 0, sizeof bins);
    int mx = 1;
    for (int i = 0; i < n; i++) { int k = LV_MIN(NB - 1, (int)((s_pts[i].avg - lo) / (hi - lo) * NB)); if (++bins[k] > mx) mx = bins[k]; }
    int bw = (R - L) / NB;
    for (int k = 0; k < NB; k++) {
        int h = (B - T) * bins[k] / mx;
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.bg_color = lv_color_hex(C_S2);
        d.border_color = lv_color_hex(C_INK);
        d.border_width = ui_hair();
        lv_area_t r = { L + k * bw + ui_hair(), B - h, L + (k + 1) * bw - ui_hair(), B };
        if (h > 0) lv_draw_rect(layer, &d, &r);
    }
    hline(layer, L, R, B, C_INK2, ui_hair());
    tsdb_info_t in;
    if (!tsdb_info(ch, &in)) memset(&in, 0, sizeof in);
    char b[24];
    fmt_val(b, sizeof b, lo, in.decimals, in.unit);
    text(layer, b, L, B + PT(2), T5F_LABEL, C_INK2, LV_TEXT_ALIGN_LEFT, PT(80));
    fmt_val(b, sizeof b, hi, in.decimals, in.unit);
    text(layer, b, R, B + PT(2), T5F_LABEL, C_INK2, LV_TEXT_ALIGN_RIGHT, PT(80));
}

/* ---- gauge ---------------------------------------------------------------------------------- */
static void draw_gauge(pc_t *p, lv_layer_t *layer, lv_area_t *a)
{
    int ch = tsdb_find(p->cfg.ch[0]);
    tsdb_info_t in;
    float v = NAN;
    if (!tsdb_info(ch, &in)) memset(&in, 0, sizeof in);      /* no such channel (yet): no sensor */
    tsdb_last(ch, &v, NULL);
    float lo = p->cfg.fixed_y ? p->cfg.ymin : 0, hi = p->cfg.fixed_y ? p->cfg.ymax : 0;
    if (!p->cfg.fixed_y) {
        float mn, mx;
        uint32_t now = plat_ms();
        if (tsdb_stats(ch, now > 3600000 ? now - 3600000 : 0, now, &mn, &mx, NULL)) { float pad = (mx - mn) * 0.25f + 0.5f; lo = mn - pad; hi = mx + pad; }
        else { lo = 0; hi = 1; }
    }
    int gdec = 0;
    nice_range(&lo, &hi, 4, &gdec);                           /* the dial's ends are tidy numbers too */
    int w = a->x2 - a->x1, h = a->y2 - a->y1;
    int r = LV_MIN(w / 2 - PT(12), h - PT(46));
    if (r < PT(12)) return;
    int cx = (a->x1 + a->x2) / 2, cy = a->y1 + PT(8) + r;
    lv_draw_arc_dsc_t d;
    lv_draw_arc_dsc_init(&d);
    d.center = (lv_point_t){ cx, cy };
    d.radius = r;
    d.width = PT(10);
    float wf = p->cfg.warn > lo && p->cfg.warn < hi ? (p->cfg.warn - lo) / (hi - lo) : 1.f;
    float df = p->cfg.down > lo && p->cfg.down < hi ? (p->cfg.down - lo) / (hi - lo) : 1.f;
    struct { float a0, a1; uint32_t c; } bands[] = { { 0, wf, 0xcfe3d8 }, { wf, df, 0xf0dfa8 }, { df, 1, 0xf2c3b6 } };
    for (int i = 0; i < 3; i++) {
        if (bands[i].a1 <= bands[i].a0) continue;
        d.color = lv_color_hex(bands[i].c);
        d.start_angle = 180 + bands[i].a0 * 180;
        d.end_angle = 180 + bands[i].a1 * 180;
        lv_draw_arc(layer, &d);
    }
    lv_draw_line_dsc_t l;
    lv_draw_line_dsc_init(&l);
    l.color = lv_color_hex(C_INK);
    l.width = ui_hair();
    for (int k = 0; k <= 10; k++) {
        float an = 3.14159f * (1 - k / 10.f);
        l.p1 = (lv_point_precise_t){ cx + (r + PT(3)) * cosf(an), cy - (r + PT(3)) * sinf(an) };
        l.p2 = (lv_point_precise_t){ cx + (r + PT(7)) * cosf(an), cy - (r + PT(7)) * sinf(an) };
        lv_draw_line(layer, &l);
    }
    char b[32];
    if (!isnan(v)) {
        float f = LV_CLAMP(0.f, (v - lo) / (hi - lo), 1.f), an = 3.14159f * (1 - f);
        l.width = PT(3);
        l.round_end = 1;
        l.p1 = (lv_point_precise_t){ cx, cy };
        l.p2 = (lv_point_precise_t){ cx + (r - PT(6)) * cosf(an), cy - (r - PT(6)) * sinf(an) };
        lv_draw_line(layer, &l);
    }
    lv_draw_rect_dsc_t hub;
    lv_draw_rect_dsc_init(&hub);
    hub.bg_color = lv_color_hex(C_FACE);
    hub.radius = LV_RADIUS_CIRCLE;
    hub.border_color = lv_color_hex(C_INK);
    hub.border_width = ui_hair();
    lv_area_t ha = { cx - PT(5), cy - PT(5), cx + PT(5), cy + PT(5) };
    lv_draw_rect(layer, &hub, &ha);
    fmt_val(b, sizeof b, v, in.decimals, in.unit);
    text(layer, b, cx, cy + PT(8), T5F_VALUE, C_INK, LV_TEXT_ALIGN_CENTER, w);
    snprintf(b, sizeof b, "%.*f", gdec, lo);                  /* the range: low in the left corner, high in the right */
    text(layer, b, a->x1 + PT(4), a->y2 - PT(14), T5F_LABEL, C_INK2, LV_TEXT_ALIGN_LEFT, PT(60));
    snprintf(b, sizeof b, "%.*f", gdec, hi);
    text(layer, b, a->x2 - PT(4), a->y2 - PT(14), T5F_LABEL, C_INK2, LV_TEXT_ALIGN_RIGHT, PT(60));
}

/* ---- stat tile -------------------------------------------------------------------------------- */
static void draw_stat(pc_t *p, lv_layer_t *layer, lv_area_t *a)
{
    int ch = tsdb_find(p->cfg.ch[0]);
    tsdb_info_t in;
    float v = NAN;
    if (!tsdb_info(ch, &in)) memset(&in, 0, sizeof in);      /* no such channel (yet): no sensor */
    tsdb_last(ch, &v, NULL);
    char b[32];
    snprintf(b, sizeof b, "%.*f", in.decimals, v);
    int x = a->x1 + PT(8), y = a->y1 + PT(4);
    text(layer, isnan(v) ? "--" : b, x, y, T5F_HERO, C_INK, LV_TEXT_ALIGN_LEFT, a->x2 - x);   /* the hero font has no dash */
    text(layer, in.unit, x, y + lv_font_get_line_height(ui_font(T5F_HERO)), T5F_META, C_INK2, LV_TEXT_ALIGN_LEFT, PT(100));
    const char *st = NULL;
    uint32_t sc = C_OK;
    if (p->cfg.down && !isnan(v) && v >= p->cfg.down) { st = "\xe2\x96\xa0 down"; sc = C_DOWN; }
    else if (p->cfg.warn && !isnan(v) && v >= p->cfg.warn) { st = "\xe2\x96\xb2 warn"; sc = C_WARN; }
    else if ((p->cfg.warn || p->cfg.down) && !isnan(v)) st = "\xe2\x97\x8f ok";
    if (!in.live) { st = "\xe2\x96\xa0 no sensor"; sc = C_DOWN; }
    if (st) text(layer, st, a->x2 - PT(6), a->y1 + PT(4), T5F_META, sc, LV_TEXT_ALIGN_RIGHT, PT(100));
    /* sparkline over the window */
    uint32_t now = plat_ms(), span = p->cfg.window_s * 1000, from = now > span ? now - span : 0;
    int n = tsdb_query(ch, from, now, 60, s_pts);
    int L = x, R = a->x2 - PT(8), T = a->y2 - PT(26), B = a->y2 - PT(6);
    if (n < 2 || B - T < PT(8)) return;
    float lo = INFINITY, hi = -INFINITY;
    for (int i = 0; i < n; i++) { lo = fminf(lo, s_pts[i].avg); hi = fmaxf(hi, s_pts[i].avg); }
    if (hi - lo < 1e-4f) hi = lo + 1;
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = lv_color_hex(C_S1);
    d.width = PT(2);
    d.round_start = d.round_end = 1;
    for (int i = 0; i < n; i++) {
        float px = L + (float)(R - L) * i / (n - 1), py = B - (B - T) * (s_pts[i].avg - lo) / (hi - lo);
        if (i) { d.p2 = (lv_point_precise_t){ px, py }; lv_draw_line(layer, &d); }
        d.p1 = (lv_point_precise_t){ px, py };
    }
}

/* ---- widget plumbing -------------------------------------------------------------------------- */
static void plot_draw(pc_t *p, lv_layer_t *layer, lv_area_t *a)
{
    if (!p->cfg.ns || !p->cfg.ch[0][0]) {
        text(layer, "No channel chosen. Use Pane > Configure.", (a->x1 + a->x2) / 2, (a->y1 + a->y2) / 2 - PT(6), T5F_LABEL, C_INK2,
             LV_TEXT_ALIGN_CENTER, a->x2 - a->x1);
        return;
    }
    switch (p->cfg.type) {
    case PC_LINE: draw_line(p, layer, a); break;
    case PC_BAR: draw_bars(p, layer, a); break;
    case PC_HIST: draw_hist(p, layer, a); break;
    case PC_GAUGE: draw_gauge(p, layer, a); break;
    case PC_STAT: draw_stat(p, layer, a); break;
    default: break;
    }
}
/* Draw the chart into its canvas. Everything else (a window dragged over it, moved, uncovered)
 * just shows that picture again: a chart used to redraw every line for each of those, which made
 * a window full of charts slow to drag. */
static void render(pc_t *p)
{
    int w = lv_obj_get_content_width(p->plot), h = lv_obj_get_content_height(p->plot);
    if (w < 4 || h < 4) return;
    if (!p->cbuf || (int)p->cbuf->header.w != w || (int)p->cbuf->header.h != h) {
        /* the new buffer in place before the old one goes: the canvas looks at its old source */
        lv_draw_buf_t *nb = lv_draw_buf_create((uint32_t)w, (uint32_t)h, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
        if (!nb) return;
        lv_canvas_set_draw_buf(p->canvas, nb);
        if (p->cbuf) lv_draw_buf_destroy(p->cbuf);
        p->cbuf = nb;
    }
    lv_canvas_fill_bg(p->canvas, lv_color_hex(C_WELL), LV_OPA_COVER);
    lv_layer_t layer;
    lv_canvas_init_layer(p->canvas, &layer);
    lv_area_t a = { 0, 0, w - 1, h - 1 };
    plot_draw(p, &layer, &a);
    lv_canvas_finish_layer(p->canvas, &layer);
    p->dirty = false;
    p->link_gen = p->link ? s_link_gen[p->link] : 0;
    p->drawn_ms = plat_ms();
}

static void eyebrow_update(pc_t *p)
{
    char b[96] = "";
    for (int s = 0; s < p->cfg.ns; s++) {
        tsdb_info_t in;
        int ch = tsdb_find(p->cfg.ch[s]);
        if (!tsdb_info(ch, &in)) continue;
        if (s) strncat(b, " + ", sizeof b - strlen(b) - 1);
        strncat(b, in.name, sizeof b - strlen(b) - 1);
    }
    char w[16];
    span_label(w, sizeof w, p->cfg.window_s);
    char out[128];
    snprintf(out, sizeof out, "%s \xc2\xb7 %s", b[0] ? b : "empty", w + 1);
    for (char *c = out; *c; c++) if (*c >= 'a' && *c <= 'z') *c -= 32;
    lv_label_set_text(p->eyebrow, out);
}

static void tick(lv_timer_t *t)
{
    pc_t *p = lv_timer_get_user_data(t);
    if (!lv_obj_is_visible(p->plot)) return;
    for (int s = 0; s < p->cfg.ns; s++) tsdb_touch(tsdb_find(p->cfg.ch[s]));   /* on screen: keep its sensors running */
    /* Repaint about as often as a pixel's worth of time passes: twice a second for the last
     * minute, every second or two for ten minutes, every few seconds for an hour or a day. */
    int px = LV_MAX(50, lv_obj_get_content_width(p->plot));
    uint32_t every = LV_CLAMP(450, p->cfg.window_s * 1000 / (uint32_t)px, 5000), now = plat_ms();
    if (p->cfg.type == PC_STAT || p->cfg.type == PC_GAUGE) every = 450;           /* a live number: keep it current */
    bool linked = p->link && p->link_gen != s_link_gen[p->link];
    if (!p->dirty && !linked && (uint32_t)(now - p->drawn_ms) < every) return;
    render(p);
    static uint32_t n;
    if (++n % 8 == 0) eyebrow_update(p);
}

static void on_touch(lv_event_t *e)
{
    pc_t *p = lv_event_get_user_data(e);
    lv_event_code_t c = lv_event_get_code(e);
    lv_indev_t *in = lv_indev_active();
    if (c == LV_EVENT_PRESSED || c == LV_EVENT_PRESSING) {
        lv_point_t pt;
        lv_indev_get_point(in, &pt);
        lv_area_t a;
        lv_obj_get_content_coords(p->plot, &a);
        p->cross = true;
        p->cross_x = pt.x - a.x1;
        render(p);
        if (p->link) s_link_gen[p->link]++;
    } else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        p->cross = false;
        if (p->link) { s_link_on[p->link] = false; s_link_gen[p->link]++; }
        render(p);
    } else if (c == LV_EVENT_SIZE_CHANGED) {
        p->dirty = true;                     /* a new size: draw it again at the next tick */
    }
}

static void free_cbuf(void *b) { lv_draw_buf_destroy(b); }
static void on_delete(lv_event_t *e)
{
    pc_t *p = lv_event_get_user_data(e);
    lv_timer_delete(p->timer);
    /* after the canvas is gone (its destructor still reads the buffer's header) */
    /* the children go after this: their events (a bubbled delete) mustn't reach a freed p */
    lv_obj_remove_event_cb_with_user_data(p->plot, on_touch, p);
    if (p->cbuf) lv_async_call(free_cbuf, p->cbuf);
    lv_free(p);
}

lv_obj_t *pchart_create(lv_obj_t *parent, const pc_cfg_t *cfg)
{
    pc_t *p = lv_malloc_zeroed(sizeof *p);
    p->cfg = *cfg;
    if (!p->cfg.window_s) p->cfg.window_s = 600;
    p->box = lv_obj_create(parent);
    lv_obj_remove_style_all(p->box);
    lv_obj_remove_flag(p->box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_layout(p->box, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(p->box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(p->box, PT(3), 0);
    p->eyebrow = ui_label(p->box, "", T5F_LABEL, C_INK2);
    lv_label_set_long_mode(p->eyebrow, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(p->eyebrow, LV_PCT(100));
    p->plot = lv_obj_create(p->box);
    lv_obj_remove_style_all(p->plot);
    lv_obj_set_width(p->plot, LV_PCT(100));
    lv_obj_set_flex_grow(p->plot, 1);
    lv_obj_set_style_bg_color(p->plot, lv_color_hex(C_WELL), 0);
    lv_obj_set_style_bg_opa(p->plot, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(p->plot, ui_hair(), 0);
    lv_obj_remove_flag(p->plot, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p->plot, LV_OBJ_FLAG_CLICKABLE);
    ui_bevel(p->plot, true);
    p->canvas = lv_canvas_create(p->plot);
    lv_obj_remove_flag(p->canvas, LV_OBJ_FLAG_CLICKABLE);    /* touches go to the plot */
    lv_obj_add_flag(p->canvas, LV_OBJ_FLAG_EVENT_BUBBLE);
    p->dirty = true;
    lv_obj_add_event_cb(p->plot, on_touch, LV_EVENT_ALL, p);
    lv_obj_add_event_cb(p->box, on_delete, LV_EVENT_DELETE, p);
    lv_obj_set_user_data(p->box, p);
    p->timer = lv_timer_create(tick, 100, p);              /* cheap when nothing's due */
    eyebrow_update(p);
    return p->box;
}

void pchart_set_cfg(lv_obj_t *chart, const pc_cfg_t *cfg)
{
    pc_t *p = lv_obj_get_user_data(chart);
    p->cfg = *cfg;
    if (!p->cfg.window_s) p->cfg.window_s = 600;
    eyebrow_update(p);
    p->dirty = true;
    if (lv_obj_is_visible(p->plot)) render(p);
}

const pc_cfg_t *pchart_cfg(lv_obj_t *chart) { return &((pc_t *)lv_obj_get_user_data(chart))->cfg; }
void pchart_link(lv_obj_t *chart, int group) { ((pc_t *)lv_obj_get_user_data(chart))->link = group & 7; }
