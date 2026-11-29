// Recorder: choose the sensor channels, how often, and where; record them to a CSV log.
// The same recorder the control strip starts (rec.h), so either one shows the other's state.
#include <stdio.h>
#include <string.h>
#include "t5desk/app.h"
#include "t5desk/plat.h"
#include "t5desk/rec.h"
#include "t5desk/theme.h"
#include "t5desk/tsdb.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

static const uint32_t EVERY_MS[] = { 100, 1000, 10000, 60000 };
static const char *const EVERY[] = { "10 times a second", "Every second", "Every 10 seconds", "Every minute" };
static const char *const WHERE_PATH[] = { "/sd/logs", "/data/logs" };
static const char *const WHERE[] = { "microSD card, logs folder", "Internal storage, logs folder" };

static struct {
    wm_win_t *w;
    lv_obj_t *checks[TSDB_MAX_CH], *every, *where, *state, *detail, *start, *stop, *bar;
    lv_timer_t *tick;
} R;

static void paint(void)
{
    if (!R.w) return;
    rec_status_t st;
    rec_status(&st);
    char a[96], b[160], sz[24];
    if (st.bytes < 1024) snprintf(sz, sizeof sz, "%llu bytes", (unsigned long long)st.bytes);
    else snprintf(sz, sizeof sz, "%.1f KB", st.bytes / 1024.0);
    if (st.active) {
        uint32_t s = (plat_ms() - st.started_ms) / 1000;
        snprintf(a, sizeof a, "Recording \xc2\xb7 %lu:%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
        snprintf(b, sizeof b, "%lu rows of %d channel%s, %s so far, to %s", (unsigned long)st.rows, st.channels, st.channels == 1 ? "" : "s", sz, st.path);
    } else if (st.error[0]) {
        snprintf(a, sizeof a, "Stopped: %s", st.error);
        snprintf(b, sizeof b, "%lu rows were saved to %s.", (unsigned long)st.rows, st.path);
    } else if (st.path[0]) {
        snprintf(a, sizeof a, "Not recording");
        snprintf(b, sizeof b, "Last log: %s, %lu rows, %s.", st.path, (unsigned long)st.rows, sz);
    } else {
        snprintf(a, sizeof a, "Not recording");
        snprintf(b, sizeof b, "Choose channels and tap Record. Each recording makes a new CSV file.");
    }
    lv_label_set_text(R.state, a);
    lv_obj_set_style_text_color(R.state, lv_color_hex(st.active ? C_DOWN : st.error[0] ? C_WARN : C_INK), 0);
    lv_label_set_text(R.detail, b);
    if (st.active) { lv_obj_add_state(R.start, LV_STATE_DISABLED); lv_obj_remove_state(R.stop, LV_STATE_DISABLED); }
    else { lv_obj_remove_state(R.start, LV_STATE_DISABLED); lv_obj_add_state(R.stop, LV_STATE_DISABLED); }
}
static void on_tick(lv_timer_t *t) { (void)t; paint(); }

static void on_record(lv_event_t *e)
{
    (void)e;
    if (rec_active()) return;
    rec_cfg_t c = { 0 };
    for (int i = 0; i < tsdb_count() && c.n < REC_MAX_CH; i++) {
        if (!R.checks[i] || !ui_check_get(R.checks[i])) continue;
        tsdb_info_t in;
        tsdb_info(i, &in);
        snprintf(c.ch[c.n++], sizeof c.ch[0], "%s", in.id);
    }
    static const char *const ok[] = { "OK" };
    if (!c.n) { wm_alert_kind(WM_NOTE, "Choose at least one channel.", "Tick the sensors you want in the log.", ok, 1, 0, NULL, NULL); return; }
    c.interval_ms = EVERY_MS[ui_popup_get(R.every)];
    snprintf(c.dir, sizeof c.dir, "%s", WHERE_PATH[ui_popup_get(R.where)]);
    plat_setting_set("rec_every", ui_popup_get(R.every));
    plat_setting_set("rec_where", ui_popup_get(R.where));
    if (!rec_start(&c)) {
        rec_status_t st;
        rec_status(&st);
        wm_alert_kind(WM_STOP, "Recording couldn't start.", st.error, ok, 1, 0, NULL, NULL);
    }
    paint();
}
static void on_stop(lv_event_t *e) { (void)e; rec_stop(); paint(); }
static void on_folder(lv_event_t *e) { (void)e; app_open("files", WHERE_PATH[ui_popup_get(R.where)]); }

static void closed(wm_win_t *w)
{
    (void)w;
    rec_off_change(paint);
    if (R.tick) lv_timer_delete(R.tick);
    memset(&R, 0, sizeof R);
}

static void rec_app_open(const char *arg)
{
    (void)arg;
    if (R.w) { wm_focus(R.w); return; }
    wm_win_cfg_t c = { .title = "Recorder", .x = -1, .w = 360, .h = 300, .app_name = "Recorder", .on_close = closed };
    R.w = wm_window(&c);
    lv_obj_t *col = lv_obj_create(wm_content(R.w));
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_remove_flag(col, LV_OBJ_FLAG_SCROLLABLE);
    ui_flex(col, LV_FLEX_FLOW_COLUMN, 8, 10);

    lv_obj_t *g = ui_group(col, "Channels", false);
    lv_obj_set_flex_flow(g, LV_FLEX_FLOW_ROW_WRAP);        /* two to a row */
    for (int i = 0; i < tsdb_count() && i < TSDB_MAX_CH; i++) {
        tsdb_info_t in;
        tsdb_info(i, &in);
        char lab[80];
        snprintf(lab, sizeof lab, "%s (%s)%s", in.name, in.unit, in.live ? "" : ", off");
        R.checks[i] = ui_check(g, lab, in.live, NULL, NULL);
        lv_obj_set_width(R.checks[i], LV_PCT(49));
    }
    if (!tsdb_count()) ui_label(g, "No sensors found yet.", T5F_BODY, C_INK2);

    g = ui_group(col, "Log", false);
    wm_item_t ev[4], wh[2];
    memset(ev, 0, sizeof ev);
    memset(wh, 0, sizeof wh);
    for (int i = 0; i < 4; i++) ev[i].label = EVERY[i];
    wh[0] = (wm_item_t){ .label = WHERE[0], .icon = "sd" };
    wh[1] = (wm_item_t){ .label = WHERE[1], .icon = "internal" };
    lv_obj_t *slot = ui_labeled(g, "Sample:", 60);
    R.every = ui_popup(slot, ev, 4, plat_setting_get("rec_every", 1), 160, NULL, NULL);
    slot = ui_labeled(g, "Save to:", 60);
    R.where = ui_popup(slot, wh, 2, plat_setting_get("rec_where", 0), 200, NULL, NULL);

    g = ui_group(col, "Status", false);
    R.state = ui_label(g, "", T5F_UI, C_INK);
    R.detail = ui_label(g, "", T5F_BODY, C_INK2);
    lv_obj_set_width(R.detail, LV_PCT(100));
    lv_label_set_long_mode(R.detail, LV_LABEL_LONG_MODE_WRAP);

    lv_obj_t *br = lv_obj_create(col);
    lv_obj_remove_style_all(br);
    lv_obj_set_size(br, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(br, LV_FLEX_FLOW_ROW, 12, 0);
    lv_obj_set_flex_align(br, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *fb = ui_button(br, "Open Folder", false, on_folder, NULL);
    lv_obj_set_style_margin_right(fb, PT(20), 0);
    R.stop = ui_button(br, "Stop", false, on_stop, NULL);
    R.start = ui_button(br, "Record", true, on_record, NULL);
    rec_on_change(paint);
    R.tick = lv_timer_create(on_tick, 1000, NULL);
    paint();
    wm_fit_height(R.w);
}

static const app_t RECORDER = { "recorder", "Recorder", "recorder", rec_app_open, true };
void app_recorder_register(void) { app_register(&RECORDER); }
