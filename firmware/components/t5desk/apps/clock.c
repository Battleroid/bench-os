// Clock: a desk accessory with three tabs: an analog face with the date, a stopwatch with laps,
// and a countdown timer that rings (an alert and its sound) when it's done.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "t5desk/app.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

#define LAPS 8
static PSRAM_BSS struct {
    wm_win_t *w;
    lv_obj_t *face, *date, *digital;
    lv_obj_t *sw_time, *sw_start, *sw_laps;
    uint32_t sw_t0, sw_acc;            /* running since t0, plus what came before */
    bool sw_on;
    uint32_t laps[LAPS];
    int nlaps;
    lv_obj_t *tm_time, *tm_start, *tm_bar;
    int tm_set_s;                      /* what it was set to */
    uint32_t tm_end, tm_left_ms;       /* running: ends at; paused: what's left */
    bool tm_on;
    int tm_part;                       /* 0 minutes, 1 seconds: which the little arrows change */
    lv_timer_t *tick;
} K;

static const char *const OK1[] = { "OK" };
static void hms(uint32_t ms, char *b, size_t n, bool tenths)
{
    uint32_t s = ms / 1000;
    if (tenths) snprintf(b, n, "%02u:%02u.%u", (unsigned)(s / 60), (unsigned)(s % 60), (unsigned)(ms / 100 % 10));
    else if (s >= 3600) snprintf(b, n, "%u:%02u:%02u", (unsigned)(s / 3600), (unsigned)(s / 60 % 60), (unsigned)(s % 60));
    else snprintf(b, n, "%02u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
}

/* ---- the face ---------------------------------------------------------------------------------- */
static void hand(lv_layer_t *l, int cx, int cy, double ang, int len, int w, uint32_t col)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = lv_color_hex(col);
    d.width = w;
    d.round_start = d.round_end = 1;
    d.p1 = (lv_point_precise_t){ cx, cy };
    d.p2 = (lv_point_precise_t){ cx + (int)lround(sin(ang) * len), cy - (int)lround(cos(ang) * len) };
    lv_draw_line(l, &d);
}
static void face_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int cx = (a.x1 + a.x2) / 2, cy = (a.y1 + a.y2) / 2, r = LV_MIN(a.x2 - a.x1, a.y2 - a.y1) / 2 - PT(2);
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE;
    d.bg_color = lv_color_hex(0xffffff);
    d.border_color = lv_color_hex(C_INK);
    d.border_width = PT(2);
    d.shadow_width = PT(6);
    d.shadow_opa = LV_OPA_30;
    d.shadow_offset_y = PT(2);
    lv_area_t fa = { cx - r, cy - r, cx + r, cy + r };
    lv_draw_rect(l, &d, &fa);
    for (int i = 0; i < 60; i++) {                     /* ticks: hours long, minutes short */
        double t = i * M_PI / 30;
        int r1 = i % 5 ? r - PT(5) : r - PT(10);
        lv_draw_line_dsc_t ln;
        lv_draw_line_dsc_init(&ln);
        ln.color = lv_color_hex(i % 5 ? 0x9a9a9a : C_INK);
        ln.width = i % 5 ? LV_MAX(1, PT(1)) : PT(2);
        ln.p1 = (lv_point_precise_t){ cx + (int)lround(sin(t) * r1), cy - (int)lround(cos(t) * r1) };
        ln.p2 = (lv_point_precise_t){ cx + (int)lround(sin(t) * (r - PT(3))), cy - (int)lround(cos(t) * (r - PT(3))) };
        lv_draw_line(l, &ln);
    }
    int y, mo, dd, hh, mi;
    if (!plat_time_local(&y, &mo, &dd, &hh, &mi)) { hh = 10; mi = 10; }
    uint32_t u = plat_unix_time();
    int ss = u ? (int)(u % 60) : 0;
    hand(l, cx, cy, ((hh % 12) + mi / 60.0) * M_PI / 6, r * 5 / 10, PT(4), C_INK);
    hand(l, cx, cy, (mi + ss / 60.0) * M_PI / 30, r * 8 / 10, PT(3), C_INK);
    hand(l, cx, cy, ss * M_PI / 30, r * 9 / 10, LV_MAX(1, PT(1)), 0xc42d16);
    lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE;
    d.bg_color = lv_color_hex(0xc42d16);
    lv_area_t hub = { cx - PT(3), cy - PT(3), cx + PT(3), cy + PT(3) };
    lv_draw_rect(l, &d, &hub);
}
static void paint_face(void)
{
    lv_obj_invalidate(K.face);
    int y, mo, d, h, mi;
    static const char *const MON[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
    static const char *const DAY[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
    char b[64];
    if (plat_time_local(&y, &mo, &d, &h, &mi)) {
        struct tm tm = { .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d, .tm_hour = 12 };
        mktime(&tm);
        snprintf(b, sizeof b, "%s, %s %d, %d", DAY[tm.tm_wday % 7], MON[(mo - 1) % 12], d, y);
    } else snprintf(b, sizeof b, "The clock isn't set: see Date & Time");
    lv_label_set_text(K.date, b);
    plat_time_text(b, sizeof b);
    lv_label_set_text(K.digital, b);
}

/* ---- stopwatch -------------------------------------------------------------------------------- */
static uint32_t sw_now(void) { return K.sw_acc + (K.sw_on ? plat_ms() - K.sw_t0 : 0); }
static void sw_paint(void)
{
    char b[24];
    hms(sw_now(), b, sizeof b, true);
    lv_label_set_text(K.sw_time, b);
    lv_label_set_text(lv_obj_get_child(K.sw_start, 0), K.sw_on ? "Stop" : sw_now() ? "Resume" : "Start");
}
static void sw_start(lv_event_t *e)
{
    (void)e;
    if (K.sw_on) { K.sw_acc = sw_now(); K.sw_on = false; }
    else { K.sw_t0 = plat_ms(); K.sw_on = true; }
    sw_paint();
}
static void sw_lap(lv_event_t *e)
{
    (void)e;
    if (!K.sw_on && !sw_now()) return;
    if (K.nlaps == LAPS) { memmove(K.laps, K.laps + 1, sizeof K.laps[0] * (LAPS - 1)); K.nlaps--; }
    K.laps[K.nlaps++] = sw_now();
    lv_obj_clean(K.sw_laps);
    for (int i = K.nlaps - 1; i >= 0; i--) {
        char b[48], t[24], d[24];
        hms(K.laps[i], t, sizeof t, true);
        hms(K.laps[i] - (i ? K.laps[i - 1] : 0), d, sizeof d, true);
        snprintf(b, sizeof b, "Lap %d    %s    +%s", i + 1, t, d);
        ui_label(K.sw_laps, b, T5F_META, C_INK);
    }
}
static void sw_reset(lv_event_t *e) { (void)e; K.sw_on = false; K.sw_acc = 0; K.nlaps = 0; lv_obj_clean(K.sw_laps); sw_paint(); }

/* ---- timer ------------------------------------------------------------------------------------ */
static uint32_t tm_left(void) { return K.tm_on ? (K.tm_end > plat_ms() ? K.tm_end - plat_ms() : 0) : K.tm_left_ms; }
static void tm_paint(void)
{
    char b[24];
    uint32_t left = tm_left();
    hms(left + 999, b, sizeof b, false);
    lv_label_set_text(K.tm_time, b);
    lv_label_set_text(lv_obj_get_child(K.tm_start, 0), K.tm_on ? "Pause" : (left && left < (uint32_t)K.tm_set_s * 1000) ? "Resume" : "Start");
    ui_usage_set(K.tm_bar, K.tm_set_s ? (int)((uint64_t)left * 1000 / ((uint32_t)K.tm_set_s * 1000)) : 0, 0);
}
static void tm_arrows(lv_event_t *e)
{
    if (K.tm_on) return;
    int dir = *(int *)lv_event_get_param(e);
    int s = K.tm_set_s + dir * (K.tm_part ? 1 : 60);
    K.tm_set_s = LV_CLAMP(0, s, 99 * 60 + 59);
    K.tm_left_ms = (uint32_t)K.tm_set_s * 1000;
    plat_setting_set("timer_s", K.tm_set_s);
    tm_paint();
}
static void tm_part(lv_event_t *e) { K.tm_part = ui_radios_get(lv_event_get_current_target_obj(e)); }
static void tm_start(lv_event_t *e)
{
    (void)e;
    if (K.tm_on) { K.tm_left_ms = tm_left(); K.tm_on = false; }
    else if (K.tm_left_ms) { K.tm_end = plat_ms() + K.tm_left_ms; K.tm_on = true; }
    tm_paint();
}
static void tm_reset(lv_event_t *e) { (void)e; K.tm_on = false; K.tm_left_ms = (uint32_t)K.tm_set_s * 1000; tm_paint(); }

static void tick(lv_timer_t *t)
{
    (void)t;
    static uint32_t last_face;
    if (plat_ms() - last_face >= 1000) { last_face = plat_ms(); paint_face(); }
    if (K.sw_on) sw_paint();
    if (K.tm_on) {
        if (!tm_left()) {
            K.tm_on = false;
            K.tm_left_ms = (uint32_t)K.tm_set_s * 1000;
            desk_wake();
            plat_sound("alert");
            wm_alert_kind(WM_NOTE, "Time's up.", "The timer has finished.", OK1, 1, 0, NULL, NULL);
        }
        tm_paint();
    }
}
static void closed(wm_win_t *w) { (void)w; lv_timer_delete(K.tick); memset(&K, 0, sizeof K); }
static lv_obj_t *row(lv_obj_t *p, int gap)
{
    lv_obj_t *r = lv_obj_create(p);
    lv_obj_remove_style_all(r);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(r, LV_FLEX_FLOW_ROW, gap, 0);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return r;
}
static void clock_open(const char *arg)
{
    if (K.w) { wm_focus(K.w); return; }
    wm_win_cfg_t c = { .title = "Clock", .x = -1, .w = 300, .h = 330, .app_name = "Clock", .on_close = closed };
    K.w = wm_window(&c);
    lv_obj_t *col = lv_obj_create(wm_content(K.w));
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, LV_PCT(100), LV_PCT(100));
    ui_flex(col, LV_FLEX_FLOW_COLUMN, 0, 8);
    static const char *const TABS[] = { "Clock", "Stopwatch", "Timer" };
    lv_obj_t *p[3];
    int sel = arg && !strcmp(arg, "timer") ? 2 : arg && !strcmp(arg, "stopwatch") ? 1 : 0;
    ui_tabs(col, TABS, 3, sel, p);
    /* Clock */
    lv_obj_set_flex_align(p[0], LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    K.face = lv_obj_create(p[0]);
    lv_obj_remove_style_all(K.face);
    lv_obj_set_size(K.face, PT(170), PT(170));
    lv_obj_add_event_cb(K.face, face_draw, LV_EVENT_DRAW_MAIN, NULL);
    K.digital = ui_label(p[0], "", T5F_UI, C_INK);
    K.date = ui_label(p[0], "", T5F_META, C_INK2);
    /* Stopwatch */
    lv_obj_set_flex_align(p[1], LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    K.sw_time = ui_label(p[1], "00:00.0", T5F_HERO, C_INK);
    lv_obj_t *r = row(p[1], 8);
    ui_button(r, "Reset", false, sw_reset, NULL);
    ui_button(r, "Lap", false, sw_lap, NULL);
    K.sw_start = ui_button(r, "Start", true, sw_start, NULL);
    K.sw_laps = lv_obj_create(p[1]);
    lv_obj_remove_style_all(K.sw_laps);
    lv_obj_set_size(K.sw_laps, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(K.sw_laps, LV_FLEX_FLOW_COLUMN, 2, 0);
    lv_obj_set_flex_align(K.sw_laps, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    /* Timer */
    lv_obj_set_flex_align(p[2], LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    r = row(p[2], 8);
    K.tm_time = ui_label(r, "05:00", T5F_HERO, C_INK);
    lv_obj_t *la = ui_little_arrows(r, tm_arrows, NULL);
    wm_help(la, "Little arrows", "Step the minutes or the seconds (choose which below). Hold to repeat.");
    lv_obj_t *seg = row(p[2], 16);
    static const char *const PARTS[] = { "Minutes", "Seconds" };
    ui_radios(seg, PARTS, 2, 0, true, tm_part, NULL);
    K.tm_bar = ui_usage(p[2], 220);
    r = row(p[2], 8);
    ui_button(r, "Reset", false, tm_reset, NULL);
    K.tm_start = ui_button(r, "Start", true, tm_start, NULL);
    K.tm_set_s = plat_setting_get("timer_s", 300);
    K.tm_left_ms = (uint32_t)K.tm_set_s * 1000;
    paint_face();
    sw_paint();
    tm_paint();
    K.tick = lv_timer_create(tick, 100, NULL);
}
static const app_t CLOCK = { "clock", "Clock", "clock", clock_open, APP_ACCESSORY };
void app_clock_register(void) { app_register(&CLOCK); }
