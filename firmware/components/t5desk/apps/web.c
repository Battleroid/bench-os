// Web Sharing: turns the Tab5's read-only web server on or off and says where to find it. It
// shares the microSD card's files (browse and download) and the live readings (a page, plus JSON
// at /api/metrics and /api/history for scripts). The server keeps running with the window closed,
// like a control panel's setting; it's off after a restart unless "Start at startup" is ticked.
#include <stdio.h>
#include <string.h>
#include "t5desk/app.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

static struct {
    wm_win_t *w;
    lv_obj_t *state, *addr, *reqs, *btn, *files, *metrics, *boot;
    lv_timer_t *tick;
} W;

static void btn_text(const char *t)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(W.btn); i++) {
        lv_obj_t *c = lv_obj_get_child(W.btn, (int32_t)i);
        if (lv_obj_check_type(c, &lv_label_class)) { lv_label_set_text(c, t); return; }
    }
}
static void refresh(void)
{
    if (!W.w) return;
    plat_web_status_t s;
    plat_web_status(&s);
    plat_wifi_status_t ws;
    plat_wifi_status(&ws);
    char b[96];
    if (s.running) {
        lv_label_set_text(W.state, "Web Sharing is on. On this Wi-Fi network, open:");
        snprintf(b, sizeof b, "http://%s/", s.ip[0] ? s.ip : "...");
        lv_label_set_text(W.addr, b);
        snprintf(b, sizeof b, "%lu request%s so far", (unsigned long)s.requests, s.requests == 1 ? "" : "s");
        lv_label_set_text(W.reqs, b);
        btn_text("Stop");
    } else {
        lv_label_set_text(W.state, ws.state == PW_CONNECTED ? "Web Sharing is off." : "Web Sharing is off. Join a Wi-Fi network first (the Network control panel).");
        lv_label_set_text(W.addr, "");
        lv_label_set_text(W.reqs, "");
        btn_text("Start");
    }
}
static bool start(char *err, size_t n)
{
    return plat_web_start(plat_setting_get("web_files", 1), plat_setting_get("web_metrics", 1), err, n);
}
static void on_btn(lv_event_t *e)
{
    (void)e;
    plat_web_status_t s;
    plat_web_status(&s);
    if (s.running) plat_web_stop();
    else {
        char err[96];
        if (!start(err, sizeof err)) {
            static const char *const ok[] = { "OK" };
            wm_alert_kind(WM_STOP, "Web Sharing couldn't start.", err, ok, 1, 0, NULL, NULL);
        }
    }
    refresh();
}
static void on_check(lv_event_t *e)
{
    lv_obj_t *c = lv_event_get_current_target_obj(e);
    const char *key = lv_event_get_user_data(e);
    plat_setting_set(key, ui_check_get(c));
    plat_web_status_t s;
    plat_web_status(&s);
    if (s.running) { char err[96]; start(err, sizeof err); }    /* running: what's shared changes at once */
}
static void on_tick(lv_timer_t *t) { (void)t; if (wm_showing(W.w)) refresh(); }
static void closed(wm_win_t *w) { (void)w; if (W.tick) lv_timer_delete(W.tick); memset(&W, 0, sizeof W); }

static void web_open(const char *arg)
{
    (void)arg;
    if (W.w) { wm_focus(W.w); return; }
    wm_win_cfg_t c = { .title = "Web Sharing", .x = -1, .w = 400, .h = 250, .app_name = "Web Sharing", .on_close = closed };
    W.w = wm_window(&c);
    lv_obj_t *b = wm_content(W.w);
    ui_flex(b, LV_FLEX_FLOW_COLUMN, 6, 10);
    lv_obj_t *top = lv_obj_create(b);
    lv_obj_remove_style_all(top);
    lv_obj_set_size(top, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(top, LV_FLEX_FLOW_ROW, 10, 0);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    wm_icon(top, "web", 32);
    lv_obj_t *col = lv_obj_create(top);
    lv_obj_remove_style_all(col);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_width(col, PT(320));
    ui_flex(col, LV_FLEX_FLOW_COLUMN, 2, 0);
    W.state = ui_label(col, "", T5F_BODY, C_INK);
    lv_obj_set_width(W.state, LV_PCT(100));
    lv_label_set_long_mode(W.state, LV_LABEL_LONG_MODE_WRAP);
    W.addr = ui_label(col, "", T5F_UI, C_S1);
    W.reqs = ui_label(col, "", T5F_META, C_INK2);
    lv_obj_t *g = ui_group(b, "Share", false);
    W.files = ui_check(g, "The microSD card's files (read only)", plat_setting_get("web_files", 1), on_check, (void *)"web_files");
    W.metrics = ui_check(g, "Readings: a live page, and JSON for scripts", plat_setting_get("web_metrics", 1), on_check, (void *)"web_metrics");
    W.boot = ui_check(g, "Start Web Sharing when the Tab5 starts", plat_setting_get("web_boot", 0), on_check, (void *)"web_boot");
    lv_obj_t *row = lv_obj_create(b);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(row, LV_FLEX_FLOW_ROW, 8, 0);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *note = ui_label(row, "Anyone on this network can see what's shared. Nothing can be changed.", T5F_META, C_INK2);
    lv_obj_set_width(note, PT(270));                          /* wrapped before the window fits its height */
    lv_label_set_long_mode(note, LV_LABEL_LONG_MODE_WRAP);
    W.btn = ui_button(row, "Start", true, on_btn, NULL);
    W.tick = lv_timer_create(on_tick, 1000, NULL);
    refresh();
    wm_fit_height(W.w);
}

/* "Start at startup": once Wi-Fi has joined, within the first two minutes */
static void boot_tick(lv_timer_t *t)
{
    static int tries;
    plat_wifi_status_t ws;
    plat_wifi_status(&ws);
    char err[96];
    if ((ws.state == PW_CONNECTED && start(err, sizeof err)) || ++tries > 60) lv_timer_delete(t);
}

static const app_t WEB = { "web", "Web Sharing", "web", web_open, APP_APPLICATION };
void app_web_register(void)
{
    app_register(&WEB);
    static bool once;
    if (!once && plat_setting_get("web_boot", 0)) lv_timer_create(boot_tick, 2000, NULL);
    once = true;
}
