// Web Sharing: turns the Tab5's web server on or off and says where to find it. It shares the
// microSD card's files (browse and download, and add or delete files if that's ticked) and the live
// readings (a page with charts, plus JSON at /api/metrics and /api/history for scripts). The server keeps running with the window closed,
// like a control panel's setting; it's off after a restart unless "Start at startup" is ticked.
// It shares on the joined Wi-Fi network, or on a network of the Tab5's own (the hotspot) for when
// there's no router around: a phone or laptop joins it with the name and password shown here.
#include <stdio.h>
#include <string.h>
#include "t5desk/app.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

enum { NET_WIFI, NET_HOTSPOT };
static struct {
    wm_win_t *w;
    lv_obj_t *state, *addr, *reqs, *btn, *net, *hs, *note;
    lv_timer_t *tick;
} W;

static int net(void) { return plat_setting_get("web_net", NET_WIFI) == NET_HOTSPOT ? NET_HOTSPOT : NET_WIFI; }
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
    plat_hotspot_t hs;
    plat_hotspot_status(&hs);
    char b[160];
    bool own = net() == NET_HOTSPOT;
    if (ui_popup_get(W.net) != net()) ui_popup_set(W.net, net());
    if (s.running && own && !hs.on && ws.enabled) plat_hotspot(true);   /* it went off under us (the C6 restarted): bring it back */
    if (own) {
        if (hs.ssid[0]) snprintf(b, sizeof b, "Network: %s     Password: %s", hs.ssid, hs.pass);
        else snprintf(b, sizeof b, "Its name and password show here once it starts.");
        lv_label_set_text(W.hs, b);
    } else {
        if (ws.state == PW_CONNECTED) snprintf(b, sizeof b, "Joined to \"%s\".", ws.ssid);
        else snprintf(b, sizeof b, "Not on a Wi-Fi network yet: join one in the Network control panel.");
        lv_label_set_text(W.hs, b);
    }
    memset(hs.pass, 0, sizeof hs.pass);
    memset(b, 0, sizeof b);
    bool up = plat_setting_get("web_upload", 0) && plat_setting_get("web_files", 1);
    if (own) lv_label_set_text(W.note, up ? "Phones may warn that this network has no internet: stay on it. Visitors can add and delete files."
                                          : "Phones may warn that this network has no internet: stay on it. Nothing can be changed.");
    else lv_label_set_text(W.note, up ? "Anyone on this network can see what's shared, and add and delete files."
                                      : "Anyone on this network can see what's shared. Nothing can be changed.");
    if (s.running && own && !hs.on) {                                  /* Wi-Fi was turned off */
        lv_label_set_text(W.state, "Web Sharing is on, but Wi-Fi was turned off. Stop, then Start, to share again.");
        lv_label_set_text(W.addr, "");
        lv_label_set_text(W.reqs, "");
        btn_text("Stop");
    } else if (s.running && own && !hs.up) {
        lv_label_set_text(W.state, "Web Sharing is on. Starting the Tab5's own network...");
        lv_label_set_text(W.addr, "");
        lv_label_set_text(W.reqs, "");
        btn_text("Stop");
    } else if (s.running) {
        lv_label_set_text(W.state, own ? "Web Sharing is on. Join the network below, then open:" : "Web Sharing is on. On this Wi-Fi network, open:");
        const char *ip = own ? s.hotspot_ip : s.ip;
        snprintf(b, sizeof b, "http://%s/", ip[0] ? ip : "...");
        lv_label_set_text(W.addr, b);
        if (own) snprintf(b, sizeof b, "%d device%s on it, %lu request%s so far", hs.clients, hs.clients == 1 ? "" : "s",
                          (unsigned long)s.requests, s.requests == 1 ? "" : "s");
        else snprintf(b, sizeof b, "%lu request%s so far", (unsigned long)s.requests, s.requests == 1 ? "" : "s");
        lv_label_set_text(W.reqs, b);
        btn_text("Stop");
    } else {
        lv_label_set_text(W.state, own ? "Web Sharing is off. Start makes a Wi-Fi network of the Tab5's own."
                          : ws.state == PW_CONNECTED ? "Web Sharing is off." : "Web Sharing is off. Join a Wi-Fi network first.");
        lv_label_set_text(W.addr, "");
        lv_label_set_text(W.reqs, "");
        btn_text("Start");
    }
}
static bool start(char *err, size_t n)
{
    if (net() == NET_HOTSPOT) plat_hotspot(true);
    plat_web_allow_upload(plat_setting_get("web_upload", 0) && plat_setting_get("web_files", 1));
    plat_web_allow_mesh(plat_setting_get("web_mesh", 0));
    return plat_web_start(plat_setting_get("web_files", 1), plat_setting_get("web_metrics", 1), err, n);
}
static void stop(void)
{
    plat_web_stop();
    plat_hotspot(false);
}
static void on_btn(lv_event_t *e)
{
    (void)e;
    plat_web_status_t s;
    plat_web_status(&s);
    if (s.running) stop();
    else {
        char err[120];
        if (!start(err, sizeof err)) {
            plat_hotspot(false);
            static const char *const ok[] = { "OK" };
            wm_alert_kind(WM_STOP, "Web Sharing couldn't start.", err, ok, 1, 0, NULL, NULL);
        }
    }
    refresh();
}
static void on_net(lv_event_t *e)
{
    int i = ui_popup_get(lv_event_get_current_target_obj(e));
    plat_setting_set("web_net", i);
    plat_web_status_t s;
    plat_web_status(&s);
    if (s.running) plat_hotspot(i == NET_HOTSPOT);          /* running: move it over at once */
    refresh();
}
static void on_check(lv_event_t *e)
{
    lv_obj_t *c = lv_event_get_current_target_obj(e);
    const char *key = lv_event_get_user_data(e);
    plat_setting_set(key, ui_check_get(c));
    refresh();                                                  /* the note says whether files can be added */
    plat_web_status_t s;
    plat_web_status(&s);
    if (s.running && strcmp(key, "web_boot")) { char err[120]; start(err, sizeof err); }   /* running: what's shared changes at once */
}
static void on_tick(lv_timer_t *t) { (void)t; if (wm_showing(W.w)) refresh(); }
static void closed(wm_win_t *w) { (void)w; if (W.tick) lv_timer_delete(W.tick); memset(&W, 0, sizeof W); }

static lv_obj_t *wrapped(lv_obj_t *parent, int font, uint32_t color, int w_pt)
{
    lv_obj_t *l = ui_label(parent, "", font, color);
    lv_obj_set_width(l, w_pt ? PT(w_pt) : LV_PCT(100));      /* wrapped before the window fits its height */
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    return l;
}
static void web_open(const char *arg)
{
    (void)arg;
    if (W.w) { wm_focus(W.w); return; }
    wm_win_cfg_t c = { .title = "Web Sharing", .x = -1, .w = 560, .h = 300, .app_name = "Web Sharing", .on_close = closed };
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
    lv_obj_set_width(col, PT(480));
    ui_flex(col, LV_FLEX_FLOW_COLUMN, 2, 0);
    W.state = wrapped(col, T5F_BODY, C_INK, 0);
    W.addr = ui_label(col, "", T5F_UI, C_S1);
    W.reqs = ui_label(col, "", T5F_META, C_INK2);

    lv_obj_t *g = ui_group(b, "Network", false);
    static const char *const NETS[] = { "This Wi-Fi network", "The Tab5's own network" };
    wm_item_t items[2];
    memset(items, 0, sizeof items);
    for (int i = 0; i < 2; i++) items[i].label = NETS[i];
    lv_obj_t *slot = ui_labeled(g, "Share on:", 80);
    W.net = ui_popup(slot, items, 2, net(), 190, on_net, NULL);
    wm_help(W.net, "Share on", "The Wi-Fi network the Tab5 has joined, or a network of its own (a hotspot, with a password) for when there's no router around.");
    W.hs = wrapped(g, T5F_META, C_INK, 500);

    g = ui_group(b, "Share", false);
    lv_obj_set_flex_flow(g, LV_FLEX_FLOW_ROW_WRAP);              /* two columns: the window stays on screen */
    static const struct { const char *label, *key; int def; } CH[] = {
        { "The card's files: browse, download", "web_files", 1 },
        { "Visitors may add and delete files", "web_upload", 0 },
        { "Readings: a live page, and JSON", "web_metrics", 1 },
        { "Mesh: messages, map and position", "web_mesh", 0 },
        { "Start Web Sharing at startup", "web_boot", 0 },
    };
    for (size_t i = 0; i < sizeof CH / sizeof CH[0]; i++)
        lv_obj_set_width(ui_check(g, CH[i].label, plat_setting_get(CH[i].key, CH[i].def), on_check, (void *)CH[i].key), LV_PCT(50));
    lv_obj_t *row = lv_obj_create(b);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(row, LV_FLEX_FLOW_ROW, 8, 0);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    W.note = wrapped(row, T5F_META, C_INK2, 420);
    W.btn = ui_button(row, "Start", true, on_btn, NULL);
    W.tick = lv_timer_create(on_tick, 1000, NULL);
    refresh();
    wm_fit_height(W.w);
}

/* "Start at startup": on the hotspot at once; on Wi-Fi once it has joined, within two minutes */
static void boot_tick(lv_timer_t *t)
{
    static int tries;
    plat_wifi_status_t ws;
    plat_wifi_status(&ws);
    char err[120];
    if (net() == NET_HOTSPOT) { start(err, sizeof err); lv_timer_delete(t); return; }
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
