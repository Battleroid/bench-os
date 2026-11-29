// Data Logger: every sensor channel in one window. A list (live value, tick to log, alert mark),
// a chart of the channel you pick, its alert thresholds, and the log itself: how often, where,
// Record and Stop. The same recorder the control strip starts (rec.h), so either one shows the
// other's state; the same alerts the desktop checks (alerts.h).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "t5desk/alerts.h"
#include "t5desk/app.h"
#include "t5desk/pchart.h"
#include "t5desk/plat.h"
#include "t5desk/rec.h"
#include "t5desk/theme.h"
#include "t5desk/tsdb.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

static const uint32_t EVERY_MS[] = { 100, 1000, 10000, 60000 };
static const char *const EVERY[] = { "10 a second", "Every second", "Every 10 s", "Every minute" };
static const char *const WHERE_PATH[] = { "/sd/logs", "/data/logs" };
static const char *const WHERE[] = { "Card", "Internal" };   /* with their volume icons */
static const uint32_t SPANS[] = { 60, 600, 3600, 86400 };
static const char *const SPAN_NAMES[] = { "Last minute", "Last 10 minutes", "Last hour", "Last 24 hours" };
#define ROW_PT 22

static PSRAM_BSS struct {
    wm_win_t *w;
    lv_obj_t *list, *rows[TSDB_MAX_CH], *checks[TSDB_MAX_CH], *vals[TSDB_MAX_CH], *marks[TSDB_MAX_CH];
    lv_obj_t *chart, *title, *above, *below, *sound, *span, *every, *where, *state, *detail, *start, *stop;
    lv_timer_t *tick;
    int n, sel;
    bool logged[TSDB_MAX_CH];
} R;

/* ---- the log --------------------------------------------------------------------------------- */
static void paint_log(void)
{
    rec_status_t st;
    rec_status(&st);
    char a[96], b[160], sz[24];
    if (st.bytes < 1024) snprintf(sz, sizeof sz, "%llu bytes", (unsigned long long)st.bytes);
    else snprintf(sz, sizeof sz, "%.1f KB", st.bytes / 1024.0);
    if (st.active) {
        uint32_t s = (plat_ms() - st.started_ms) / 1000;
        snprintf(a, sizeof a, "Recording \xc2\xb7 %lu:%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
        snprintf(b, sizeof b, "%lu rows of %d channel%s, %s, to %s", (unsigned long)st.rows, st.channels, st.channels == 1 ? "" : "s", sz, st.path);
    } else if (st.error[0]) {
        snprintf(a, sizeof a, "Stopped: %s", st.error);
        snprintf(b, sizeof b, "%lu rows were saved to %s.", (unsigned long)st.rows, st.path);
    } else if (st.path[0]) {
        snprintf(a, sizeof a, "Not recording");
        snprintf(b, sizeof b, "Last log: %s, %lu rows, %s.", st.path, (unsigned long)st.rows, sz);
    } else {
        snprintf(a, sizeof a, "Not recording");
        snprintf(b, sizeof b, "Tick the channels to log, then Record. Each recording is a new CSV file.");
    }
    lv_label_set_text(R.state, a);
    lv_obj_set_style_text_color(R.state, lv_color_hex(st.active ? C_DOWN : st.error[0] ? C_WARN : C_INK), 0);
    lv_label_set_text(R.detail, b);
    if (st.active) { lv_obj_add_state(R.start, LV_STATE_DISABLED); lv_obj_remove_state(R.stop, LV_STATE_DISABLED); }
    else { lv_obj_remove_state(R.start, LV_STATE_DISABLED); lv_obj_add_state(R.stop, LV_STATE_DISABLED); }
}
static void paint(void) { if (R.w) paint_log(); }
static void on_record(lv_event_t *e)
{
    (void)e;
    if (rec_active()) return;
    rec_cfg_t c = { 0 };
    for (int i = 0; i < R.n && c.n < REC_MAX_CH; i++) {
        if (!ui_check_get(R.checks[i])) continue;
        tsdb_info_t in;
        if (tsdb_info(i, &in)) snprintf(c.ch[c.n++], sizeof c.ch[0], "%s", in.id);
    }
    static const char *const ok[] = { "OK" };
    if (!c.n) { wm_alert_kind(WM_NOTE, "Choose at least one channel.", "Tick the channels you want in the log.", ok, 1, 0, NULL, NULL); return; }
    c.interval_ms = EVERY_MS[ui_popup_get(R.every)];
    snprintf(c.dir, sizeof c.dir, "%s", WHERE_PATH[ui_popup_get(R.where)]);
    plat_setting_set("rec_every", ui_popup_get(R.every));
    plat_setting_set("rec_where", ui_popup_get(R.where));
    if (!rec_start(&c)) {
        rec_status_t st;
        rec_status(&st);
        wm_alert_kind(WM_STOP, "Recording couldn't start.", st.error, ok, 1, 0, NULL, NULL);
    }
    paint_log();
}
static void on_stop(lv_event_t *e) { (void)e; rec_stop(); paint_log(); }
static void on_folder(lv_event_t *e) { (void)e; app_open("files", WHERE_PATH[ui_popup_get(R.where)]); }

/* ---- the selected channel: its chart and its alert ------------------------------------------- */
static void fmt_num(char *b, size_t n, float v, int dec) { snprintf(b, n, "%.*f", dec, v); }
static void show_selected(void)
{
    tsdb_info_t in;
    if (R.sel < 0 || !tsdb_info(R.sel, &in)) {
        lv_label_set_text(R.title, "Pick a channel on the left");
        return;
    }
    char t[96];
    snprintf(t, sizeof t, "%s \xc2\xb7 %s", in.name, in.source);
    lv_label_set_text(R.title, t);
    pc_cfg_t c = *pchart_cfg(R.chart);
    memset(c.ch, 0, sizeof c.ch);
    snprintf(c.ch[0], sizeof c.ch[0], "%s", in.id);
    c.ns = 1;
    c.window_s = SPANS[ui_popup_get(R.span)];
    pchart_set_cfg(R.chart, &c);
    alert_t a;
    bool has = alert_get(in.id, &a);
    char b[24] = "";
    if (has && a.has_above) fmt_num(b, sizeof b, a.above, in.decimals);
    lv_textarea_set_text(R.above, b);
    b[0] = 0;
    if (has && a.has_below) fmt_num(b, sizeof b, a.below, in.decimals);
    lv_textarea_set_text(R.below, b);
    ui_check_set(R.sound, !has || a.sound);
    for (int i = 0; i < R.n; i++) lv_obj_set_style_bg_opa(R.rows[i], i == R.sel ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
}
static void on_row(lv_event_t *e) { R.sel = (int)(intptr_t)lv_event_get_user_data(e); show_selected(); }
static void on_span(lv_event_t *e) { (void)e; plat_setting_set("log_span", ui_popup_get(R.span)); show_selected(); }
static bool parse(const char *s, float *v)
{
    while (*s == ' ') s++;
    if (!*s) return false;
    char *end;
    *v = strtof(s, &end);
    return end != s;
}
static void on_set_alert(lv_event_t *e)
{
    (void)e;
    tsdb_info_t in;
    if (R.sel < 0 || !tsdb_info(R.sel, &in)) return;
    alert_t a = { .sound = ui_check_get(R.sound) };
    a.has_above = parse(lv_textarea_get_text(R.above), &a.above);
    a.has_below = parse(lv_textarea_get_text(R.below), &a.below);
    static const char *const ok[] = { "OK" };
    if (a.has_above && a.has_below && a.below >= a.above) {
        wm_alert_kind(WM_NOTE, "Below must be under Above.", "An alert fires outside the range between them.", ok, 1, 0, NULL, NULL);
        return;
    }
    alert_set(in.id, &a);
    plat_sound("click");
    show_selected();
}
static void on_clear_alert(lv_event_t *e)
{
    (void)e;
    tsdb_info_t in;
    if (R.sel < 0 || !tsdb_info(R.sel, &in)) return;
    alert_set(in.id, NULL);
    show_selected();
}

/* ---- the list ------------------------------------------------------------------------------- */
static void build_list(void)
{
    lv_obj_clean(R.list);
    R.n = LV_MIN(tsdb_count(), TSDB_MAX_CH);
    for (int i = 0; i < R.n; i++) {
        tsdb_info_t in;
        tsdb_info(i, &in);
        lv_obj_t *r = lv_obj_create(R.list);
        lv_obj_remove_style_all(r);
        lv_obj_set_size(r, LV_PCT(100), PT(ROW_PT));
        ui_flex(r, LV_FLEX_FLOW_ROW, 4, 0);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_bg_color(r, lv_color_hex(C_THUMB), 0);
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(r, on_row, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        R.rows[i] = r;
        R.checks[i] = ui_check(r, "", R.logged[i] || (rec_active() ? false : in.live && i < 4 && strncmp(in.id, "mic.", 4)), NULL, NULL);   /* not the mic by default: logging it keeps it open */
        lv_obj_set_style_margin_left(R.checks[i], PT(4), 0);
        lv_obj_t *nm = ui_label(r, in.name, T5F_BODY, C_INK);
        lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_width(nm, 1);
        lv_obj_set_flex_grow(nm, 1);
        R.vals[i] = ui_label(r, "--", T5F_META, C_INK);
        lv_obj_set_width(R.vals[i], PT(84));
        lv_obj_set_style_text_align(R.vals[i], LV_TEXT_ALIGN_RIGHT, 0);
        R.marks[i] = ui_label(r, "", T5F_META, C_DOWN);       /* an alert: a dot; tripped: a word */
        lv_obj_set_width(R.marks[i], PT(34));
        lv_obj_set_style_margin_right(R.marks[i], PT(4), 0);
    }
    if (!R.n) ui_label(R.list, "No sensors found yet.", T5F_BODY, C_INK2);
}
static void refresh_values(void)
{
    uint32_t now = plat_ms();
    for (int i = 0; i < R.n; i++) {
        tsdb_info_t in;
        float v;
        uint32_t t;
        char b[40];
        if (!tsdb_info(i, &in)) continue;
        if (tsdb_last(i, &v, &t) && in.live && (int32_t)(now - t) < 15000) snprintf(b, sizeof b, "%.*f %s", in.decimals, v, in.unit);
        else snprintf(b, sizeof b, in.live ? "-- %s" : "off", in.unit);
        if (strcmp(lv_label_get_text(R.vals[i]), b)) lv_label_set_text(R.vals[i], b);
        alert_t a;
        int st = alert_state(in.id);
        const char *m = !alert_get(in.id, &a) ? "" : st > 0 ? "high" : st < 0 ? "low" : "\xe2\x97\x8f";
        if (strcmp(lv_label_get_text(R.marks[i]), m)) lv_label_set_text(R.marks[i], m);
        lv_obj_set_style_text_color(R.marks[i], lv_color_hex(st ? C_DOWN : C_INK2), 0);
    }
}
static void on_tick(lv_timer_t *t)
{
    (void)t;
    if (!wm_showing(R.w)) return;
    if (tsdb_count() != R.n) {                                /* a sensor appeared: show it */
        for (int i = 0; i < R.n; i++) R.logged[i] = ui_check_get(R.checks[i]);
        build_list();
        show_selected();
    }
    refresh_values();
    paint_log();
}

static void closed(wm_win_t *w)
{
    (void)w;
    rec_off_change(paint);
    if (R.tick) lv_timer_delete(R.tick);
    memset(&R, 0, sizeof R);
}

static lv_obj_t *box(lv_obj_t *parent, lv_flex_flow_t flow, int gap)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    ui_flex(o, flow, gap, 0);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return o;
}
static void rec_app_open(const char *arg)
{
    (void)arg;
    if (R.w) { wm_focus(R.w); return; }
    R.sel = -1;
    wm_win_cfg_t c = { .title = "Data Logger", .x = -1, .w = 620, .h = 330, .resizable = true, .min_w = 520, .min_h = 300,
                       .app_name = "Data Logger", .on_close = closed };
    R.w = wm_window(&c);
    lv_obj_t *b = wm_content(R.w);
    ui_flex(b, LV_FLEX_FLOW_ROW, 10, 8);

    /* left: every channel, Finder list style */
    lv_obj_t *left = lv_obj_create(b);
    lv_obj_remove_style_all(left);
    lv_obj_set_size(left, PT(270), LV_PCT(100));
    ui_flex(left, LV_FLEX_FLOW_COLUMN, 0, 0);
    lv_obj_set_style_border_color(left, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(left, ui_hair(), 0);
    lv_obj_set_style_pad_all(left, ui_hair(), 0);
    lv_obj_t *hdr = box(left, LV_FLEX_FLOW_ROW, 0);
    lv_obj_set_height(hdr, PT(17));
    lv_obj_set_style_border_color(hdr, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(hdr, ui_hair(), 0);
    lv_obj_set_style_border_side(hdr, LV_BORDER_SIDE_BOTTOM, 0);
    static const char *const H[] = { "Log", "Channel", "Now", "Alert" };
    static const int HW[] = { 30, 0, 88, 40 };
    for (int k = 0; k < 4; k++) {
        lv_obj_t *h = lv_obj_create(hdr);
        lv_obj_remove_style_all(h);
        lv_obj_set_height(h, LV_PCT(100));
        if (HW[k]) lv_obj_set_width(h, PT(HW[k])); else lv_obj_set_flex_grow(h, 1);
        lv_obj_set_style_bg_color(h, lv_color_hex(k == 1 ? 0xa8a8a8 : C_FACE), 0);
        lv_obj_set_style_bg_opa(h, LV_OPA_COVER, 0);
        ui_bevel(h, false);
        lv_obj_t *l = ui_label(h, H[k], T5F_BODY, C_INK);
        lv_obj_center(l);
    }
    R.list = ui_scrollview(left, false);
    lv_obj_set_width(R.list, LV_PCT(100));
    lv_obj_set_flex_grow(R.list, 1);
    lv_obj_set_style_bg_color(R.list, lv_color_hex(C_HI), 0);
    lv_obj_set_style_bg_opa(R.list, LV_OPA_COVER, 0);
    ui_flex(R.list, LV_FLEX_FLOW_COLUMN, 0, 0);

    /* right: the chart, the alert, the log */
    lv_obj_t *right = lv_obj_create(b);
    lv_obj_remove_style_all(right);
    lv_obj_set_height(right, LV_PCT(100));
    lv_obj_set_flex_grow(right, 1);
    ui_flex(right, LV_FLEX_FLOW_COLUMN, 6, 0);
    lv_obj_t *trow = box(right, LV_FLEX_FLOW_ROW, 6);
    R.title = ui_label(trow, "", T5F_UI, C_INK);
    lv_label_set_long_mode(R.title, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(R.title, 1);
    lv_obj_set_height(R.title, lv_font_get_line_height(ui_font(T5F_UI)));   /* one line, cut with ... */
    lv_obj_set_flex_grow(R.title, 1);
    wm_item_t sp[4];
    memset(sp, 0, sizeof sp);
    for (int i = 0; i < 4; i++) sp[i].label = SPAN_NAMES[i];
    R.span = ui_popup(trow, sp, 4, LV_CLAMP(0, plat_setting_get("log_span", 1), 3), 120, on_span, NULL);
    lv_obj_t *ch = lv_obj_create(right);
    lv_obj_remove_style_all(ch);
    lv_obj_set_width(ch, LV_PCT(100));
    lv_obj_set_flex_grow(ch, 1);
    pc_cfg_t pc = { .type = PC_LINE, .ns = 0, .window_s = 600 };
    R.chart = pchart_create(ch, &pc);
    lv_obj_set_size(R.chart, LV_PCT(100), LV_PCT(100));

    lv_obj_t *g = ui_group(right, "Alert", false);
    lv_obj_t *ar = box(g, LV_FLEX_FLOW_ROW, 6);
    ui_label(ar, "Above:", T5F_UI, C_INK);
    R.above = ui_field(ar, "", 60);
    ui_label(ar, "Below:", T5F_UI, C_INK);
    R.below = ui_field(ar, "", 60);
    R.sound = ui_check(ar, "Sound", true, NULL, NULL);
    lv_obj_t *ab = box(g, LV_FLEX_FLOW_ROW, 8);
    lv_obj_set_flex_align(ab, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    ui_button(ab, "Clear", false, on_clear_alert, NULL);
    lv_obj_t *sa = ui_button(ab, "Set Alert", false, on_set_alert, NULL);
    wm_help(sa, "Alert", "When the reading goes above Above or below Below, the desktop says so (and beeps, with Sound). Leave a box empty to skip that side.");

    g = ui_group(right, "Log", false);
    wm_item_t ev[4], wh[2];
    memset(ev, 0, sizeof ev);
    memset(wh, 0, sizeof wh);
    for (int i = 0; i < 4; i++) ev[i].label = EVERY[i];
    wh[0] = (wm_item_t){ .label = WHERE[0], .icon = "sd" };
    wh[1] = (wm_item_t){ .label = WHERE[1], .icon = "internal" };
    lv_obj_t *lr = box(g, LV_FLEX_FLOW_ROW, 6);
    R.every = ui_popup(lr, ev, 4, plat_setting_get("rec_every", 1), 104, NULL, NULL);
    R.where = ui_popup(lr, wh, 2, plat_setting_get("rec_where", 0), 104, NULL, NULL);
    ui_button(lr, "Folder", false, on_folder, NULL);
    R.detail = ui_label(g, "", T5F_META, C_INK2);
    lv_obj_set_width(R.detail, LV_PCT(100));
    lv_obj_set_height(R.detail, lv_font_get_line_height(ui_font(T5F_META)));
    lv_label_set_long_mode(R.detail, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_t *br = box(g, LV_FLEX_FLOW_ROW, 8);               /* the state, then the buttons */
    R.state = ui_label(br, "", T5F_UI, C_INK);
    lv_label_set_long_mode(R.state, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(R.state, 1);
    lv_obj_set_height(R.state, lv_font_get_line_height(ui_font(T5F_UI)));
    lv_obj_set_flex_grow(R.state, 1);
    R.stop = ui_button(br, "Stop", false, on_stop, NULL);
    R.start = ui_button(br, "Record", true, on_record, NULL);

    build_list();
    if (R.n) R.sel = 0;
    show_selected();
    refresh_values();
    rec_on_change(paint);
    R.tick = lv_timer_create(on_tick, 1000, NULL);
    paint_log();
}

static const app_t RECORDER = { "recorder", "Data Logger", "recorder", rec_app_open, true };
void app_recorder_register(void) { app_register(&RECORDER); }
