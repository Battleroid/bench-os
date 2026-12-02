// Built-in apps: About, the control panels (each its own small window, chosen from the
// system menu's Control Panels submenu; changes apply at once), and Notes.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "t5desk/app.h"
#include "t5desk/lrt.h"
#include "t5desk/plat.h"
#include "t5desk/tsdb.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

static lv_obj_t *column(lv_obj_t *parent, int gap, int pad)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    ui_flex(c, LV_FLEX_FLOW_COLUMN, gap, pad);
    return c;
}
static lv_obj_t *hrow(lv_obj_t *parent, int gap)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    ui_flex(r, LV_FLEX_FLOW_ROW, gap, 0);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return r;
}

/* ---- About --------------------------------------------------------------------------- */
/* About This Computer: the version, what's installed, and live processor and memory use as
 * gradient bars (dark = in use, pale = set aside), refreshed every second. */
#define ABOUT_APPS 4
static PSRAM_BSS struct {
    wm_win_t *w;
    lv_obj_t *largest, *uptime, *cpu_bar[2], *cpu_pct[2], *int_bar, *int_txt, *ps_bar, *ps_txt;
    lv_obj_t *apps;                       /* rows for the open apps using the most memory */
    int napps;
    char names[ABOUT_APPS][48];
    lv_obj_t *app_bar[ABOUT_APPS], *app_txt[ABOUT_APPS];
    lv_timer_t *tick;
} A;

static void kb_text(char *b, size_t n, size_t bytes)
{
    if (bytes >= 1024 * 1024) snprintf(b, n, "%.1f MB", bytes / 1048576.0);
    else snprintf(b, n, "%u K", (unsigned)((bytes + 512) / 1024));
}
static void used_of(char *b, size_t n, size_t used, size_t total)
{
    char u[16], t[16];
    kb_text(u, sizeof u, used);
    kb_text(t, sizeof t, total);
    snprintf(b, n, "%s of %s", u, t);
}
/* one row: icon, name, the bar, and its numbers at the right */
static void usage_row(lv_obj_t *parent, const char *icon, const char *name, lv_obj_t **bar, lv_obj_t **txt)
{
    lv_obj_t *r = hrow(parent, 8);
    lv_obj_set_width(r, LV_PCT(100));
    lv_obj_t *ic = wm_icon(r, icon, 16);
    lv_obj_remove_flag(ic, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *nl = ui_label(r, name, T5F_BODY, C_INK);
    lv_obj_set_width(nl, PT(118));
    lv_label_set_long_mode(nl, LV_LABEL_LONG_MODE_DOTS);
    *bar = ui_usage(r, 150);
    *txt = ui_label(r, "", T5F_META, C_INK2);
}
/* the open apps using the most memory: their windows (wm_app_memory), plus what an app reports
 * itself (app_t.mem) and a Lua app's heap */
typedef struct { const char *name, *icon; size_t bytes; } about_app_t;
static int by_bytes(const void *a, const void *b)
{
    size_t x = ((const about_app_t *)a)->bytes, y = ((const about_app_t *)b)->bytes;
    return x < y ? 1 : x > y ? -1 : 0;
}
static int about_apps(about_app_t *out, int max)
{
    wm_app_mem_t m[24];
    about_app_t all[24];
    int n = wm_app_memory(m, 24), k = 0;
    for (int i = 0; i < n; i++) {
        about_app_t e = { m[i].app[0] ? m[i].app : "Desktop", "doc", m[i].bytes };
        for (int j = 0; j < app_count(); j++) {
            const app_t *a = app_at(j);
            if (strcmp(a->name, e.name)) continue;
            e.icon = a->icon;
            if (a->mem) e.bytes += a->mem();
        }
        if (!strcmp(e.name, "Desktop")) e.icon = "bench";
        const char *ln, *li;
        size_t mem, cap;
        for (int j = 0; lrt_usage(j, &ln, &li, &mem, &cap); j++) if (!strcmp(ln, e.name)) { e.bytes += mem; if (li) e.icon = li; }
        all[k++] = e;
    }
    qsort(all, k, sizeof all[0], by_bytes);
    if (k > max) k = max;
    memcpy(out, all, sizeof all[0] * (size_t)k);
    return k;
}
static void about_apps_rebuild(void)
{
    lv_obj_clean(A.apps);
    about_app_t e[24];
    A.napps = about_apps(e, ABOUT_APPS);
    for (int i = 0; i < A.napps; i++) {
        snprintf(A.names[i], sizeof A.names[0], "%s", e[i].name);
        usage_row(A.apps, e[i].icon, e[i].name, &A.app_bar[i], &A.app_txt[i]);
    }
    if (!A.napps) ui_label(A.apps, "No applications are open.", T5F_META, C_INK2);
}
static void about_tick(lv_timer_t *t)
{
    (void)t;
    if (!A.w) return;
    plat_usage_t u;
    plat_usage(&u);
    char b[48];
    kb_text(b, sizeof b, u.ps_largest);
    lv_label_set_text(A.largest, b);
    snprintf(b, sizeof b, "%lu:%02lu:%02lu", (unsigned long)(u.uptime_s / 3600), (unsigned long)(u.uptime_s / 60 % 60), (unsigned long)(u.uptime_s % 60));
    lv_label_set_text(A.uptime, b);
    for (int c = 0; c < 2; c++) {
        ui_usage_set(A.cpu_bar[c], u.cpu[c] * 10, 0);
        snprintf(b, sizeof b, "%d%%", u.cpu[c]);
        lv_label_set_text(A.cpu_pct[c], b);
    }
    size_t iu = u.int_total - u.int_free, pu = u.ps_total - u.ps_free;
    ui_usage_set(A.int_bar, (int)((uint64_t)iu * 1000 / LV_MAX(u.int_total, 1)), 0);
    used_of(b, sizeof b, iu, u.int_total);
    lv_label_set_text(A.int_txt, b);
    ui_usage_set(A.ps_bar, (int)((uint64_t)pu * 1000 / LV_MAX(u.ps_total, 1)), 0);
    used_of(b, sizeof b, pu, u.ps_total);
    lv_label_set_text(A.ps_txt, b);
    /* applications: rebuild the rows when the set or the order changes, else just update them */
    about_app_t e[ABOUT_APPS];
    int n = about_apps(e, ABOUT_APPS);
    bool same = n == A.napps;
    for (int i = 0; same && i < n; i++) same = !strcmp(e[i].name, A.names[i]);
    if (!same) { about_apps_rebuild(); wm_fit_height(A.w); }
    size_t top = n ? LV_MAX(e[0].bytes, 1) : 1;
    for (int i = 0; i < A.napps && i < n; i++) {
        ui_usage_set(A.app_bar[i], (int)((uint64_t)e[i].bytes * 1000 / top), 0);
        kb_text(b, sizeof b, e[i].bytes);
        lv_label_set_text(A.app_txt[i], b);
    }
}
static void about_closed(wm_win_t *w)
{
    (void)w;
    if (A.tick) lv_timer_delete(A.tick);
    memset(&A, 0, sizeof A);
}
static lv_obj_t *fact(lv_obj_t *parent, const char *label, const char *value)
{
    lv_obj_t *r = hrow(parent, 4);
    ui_label(r, label, T5F_META, C_INK2);
    return ui_label(r, value, T5F_META, C_INK);
}
static void about_open(const char *arg)
{
    (void)arg;
    if (A.w) { wm_focus(A.w); return; }
    wm_win_cfg_t c = { .title = "About This Computer", .x = -1, .w = 470, .h = 300, .app_name = "Desktop", .on_close = about_closed };
    A.w = wm_window(&c);
    lv_obj_t *col = column(wm_content(A.w), 8, 12);

    plat_usage_t u;
    plat_usage(&u);
    lv_obj_t *top = hrow(col, 14);
    lv_obj_set_width(top, LV_PCT(100));
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    wm_icon(top, "bench", 48);
    lv_obj_t *id = column(top, 2, 0);
    lv_obj_set_width(id, LV_SIZE_CONTENT);
    ui_label(id, "Bench OS", T5F_HERO, C_INK);
    ui_label(id, "version " BENCH_VERSION " \xc2\xb7 Lua 5.4", T5F_META, C_INK2);
    ui_label(id, "M5Stack Tab5", T5F_META, C_INK2);
    ui_label(id, "LVGL 9.6 \xc2\xb7 drivers from tab5os", T5F_META, C_INK2);
    lv_obj_t *facts = column(top, 2, 0);
    lv_obj_set_flex_grow(facts, 1);
    lv_obj_set_width(facts, LV_SIZE_CONTENT);
    lv_obj_set_flex_align(facts, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    char b[48];
    snprintf(b, sizeof b, "%u MB", (unsigned)((u.ps_total + (2 << 20) - 1) >> 20));
    fact(facts, "Built-in Memory:", b);
    kb_text(b, sizeof b, u.int_total);
    fact(facts, "Internal RAM:", b);
    A.largest = fact(facts, "Largest Unused Block:", "");
    A.uptime = fact(facts, "Up for:", "");
    fact(facts, "", u.chip ? u.chip : "");

    lv_obj_t *g = ui_group(col, "Processor and Memory", false);   /* one group: room for the app list */
    for (int i = 0; i < 2; i++) {
        snprintf(b, sizeof b, "Core %d", i + 1);
        usage_row(g, "chip", b, &A.cpu_bar[i], &A.cpu_pct[i]);
    }
    usage_row(g, "internal", "Internal RAM", &A.int_bar, &A.int_txt);
    usage_row(g, "internal", "PSRAM", &A.ps_bar, &A.ps_txt);
    g = ui_group(col, "Applications", false);
    A.apps = column(g, 4, 0);
    about_apps_rebuild();
    A.tick = lv_timer_create(about_tick, 1000, NULL);
    about_tick(NULL);
    wm_fit_height(A.w);
}
static const app_t ABOUT = { "about", "About This Computer", "bench", about_open, false };
void app_about_register(void) { app_register(&ABOUT); }

/* ---- control panels ------------------------------------------------------------------ */
enum { P_APPEARANCE, P_DATETIME, P_DISPLAY, P_ENERGY, P_NETWORK, P_SOUND, P_TOUCH, P_N };
static const char *const PANEL_ID[P_N] = { "appearance", "datetime", "display", "energy", "network", "sound", "touch" };
static const char *const PANEL_TITLE[P_N] = { "Appearance", "Date, Time & Units", "Display", "Energy", "Network", "Sound", "Touch & Keyboard" };
static wm_win_t *s_panel[P_N];

static void net_closed_hook(void);
static void panel_closed(wm_win_t *w)
{
    if (s_panel[P_NETWORK] == w) { s_panel[P_NETWORK] = NULL; net_closed_hook(); }
    for (int i = 0; i < P_N; i++) if (s_panel[i] == w) s_panel[i] = NULL;
}
static lv_obj_t *panel_window(int p, int w, int h)
{
    wm_win_cfg_t c = { .title = PANEL_TITLE[p], .x = -1, .w = w, .h = h, .app_name = "Control Panels", .on_close = panel_closed };
    s_panel[p] = wm_window(&c);
    return column(wm_content(s_panel[p]), 8, 10);
}

/* Appearance */
static const char *const WALL_NAMES[] = { "Classic blue", "Periwinkle weave", "Graphite", "Bench green" };
static const uint32_t WALL_SW[] = { 0x34428e, 0x5d64b8, 0x55575e, 0x3d6f73 };
static void on_wall(lv_event_t *e) { int i = ui_popup_get(lv_event_get_current_target_obj(e)); plat_setting_set("wall", i); wm_set_wallpaper(i); }
static void on_dblcoll(lv_event_t *e) { plat_setting_set("dblcoll", ui_check_get(lv_event_get_current_target_obj(e))); }
/* the desktop picture: None, or the chosen picture tiled, filling or stretched */
static lv_obj_t *s_pic_caption;
static void pic_caption(void)
{
    if (!s_pic_caption || !lv_obj_is_valid(s_pic_caption)) return;
    char path[200], b[96];
    if (wm_desktop_picture(path, sizeof path, NULL)) { const char *s = strrchr(path, '/'); snprintf(b, sizeof b, "%s", s ? s + 1 : path); }
    else snprintf(b, sizeof b, "choose one in Picture Viewer's Picture menu");
    lv_label_set_text(s_pic_caption, b);
}
static void on_pic_mode(lv_event_t *e)
{
    lv_obj_t *p = lv_event_get_current_target_obj(e);
    int i = ui_popup_get(p);
    char path[200], err[96];
    bool have = wm_desktop_picture(path, sizeof path, NULL);
    static const char *const ok[] = { "OK" };
    if (i == 0) wm_set_desktop_picture(NULL, 0, err, sizeof err);
    else if (!have) {
        ui_popup_set(p, 0);
        wm_alert_kind(WM_NOTE, "Choose a picture first.", "Open one in Picture Viewer and choose Set as Desktop Picture from its Picture menu.", ok, 1, 0, NULL, NULL);
    } else if (!wm_set_desktop_picture(path, i - 1, err, sizeof err)) wm_alert_kind(WM_STOP, "The picture can't be used.", err, ok, 1, 0, NULL, NULL);
    pic_caption();
}
static void appearance_build(void)
{
    lv_obj_t *b = panel_window(P_APPEARANCE, 340, 240);
    lv_obj_t *g = ui_group(b, "Desktop", false);
    wm_item_t walls[4];
    memset(walls, 0, sizeof walls);
    for (int i = 0; i < 4; i++) { walls[i].label = WALL_NAMES[i]; walls[i].swatch = WM_SWATCH(WALL_SW[i]); }
    lv_obj_t *slot = ui_labeled(g, "Wallpaper:", 80);
    lv_obj_t *pw = ui_popup(slot, walls, 4, plat_setting_get("wall", 0), 170, on_wall, NULL);
    wm_help(pw, "Wallpaper", "The pattern behind every window.");
    static const char *const MODES[] = { "None", "Tile", "Fill", "Stretch" };
    wm_item_t modes[4];
    memset(modes, 0, sizeof modes);
    for (int i = 0; i < 4; i++) modes[i].label = MODES[i];
    int mode = 0;
    int sel = wm_desktop_picture(NULL, 0, &mode) ? mode + 1 : 0;
    slot = ui_labeled(g, "Picture:", 80);
    lv_obj_t *pp = ui_popup(slot, modes, 4, sel, 170, on_pic_mode, NULL);
    wm_help(pp, "Desktop picture", "A picture over the pattern: repeated (Tile), covering the screen (Fill, the edges cropped) or squeezed to fit (Stretch).");
    s_pic_caption = ui_caption(g, "", 85);
    pic_caption();
    g = ui_group(b, "Windows", false);
    lv_obj_t *ck = ui_check(g, "Double-tap a title bar to collapse it", plat_setting_get("dblcoll", 1), on_dblcoll, NULL);
    wm_help(ck, "Double-tap to collapse", "When on, double-tapping a title bar rolls the window up to just its title.");
}

/* Display */
static void on_bright(lv_event_t *e)
{
    int v = ui_slider_get(lv_event_get_current_target_obj(e));
    plat_set_brightness(LV_MAX(5, v));
    plat_setting_set("bright", v);
}
static void on_scale(lv_event_t *e)
{
    int i = ui_popup_get(lv_event_get_current_target_obj(e));
    if (i == plat_setting_get("scale", UI_SCALE_2X)) return;
    plat_setting_set("scale", i);
    ui_set_scale(i);
    desk_restart();
}
static void display_build(void)
{
    lv_obj_t *b = panel_window(P_DISPLAY, 320, 200);
    lv_obj_t *g = ui_group(b, "Brightness", false);
    lv_obj_t *r = hrow(g, 6);
    wm_icon(r, "bright", 12);
    lv_obj_t *sl = ui_slider(r, 200, 5, 100, plat_setting_get("bright", 80), 0, false, on_bright, NULL);
    wm_help(sl, "Brightness", "Drag, or tap anywhere along the groove.");
    wm_icon(r, "bright", 18);
    g = ui_group(b, "Size of everything", false);
    wm_item_t scales[3];
    memset(scales, 0, sizeof scales);
    scales[0].label = "1x (smallest)";
    scales[1].label = "1.5x";
    scales[2].label = "2x (standard)";
    lv_obj_t *slot = ui_labeled(g, "Scale:", 50);
    ui_popup(slot, scales, 3, plat_setting_get("scale", UI_SCALE_2X), 150, on_scale, NULL);
    ui_caption(g, "Windows reopen at the new size.", 55);
}

/* Energy: the battery, and when the display sleeps */
static const int SLEEP_MIN[] = { 1, 2, 5, 10, 30, 0 };
static struct { lv_obj_t *bar, *state, *detail; } E;
static void energy_paint(lv_timer_t *t)
{
    (void)t;
    if (!E.bar) return;
    plat_battery_t b;
    plat_battery(&b);
    char a[96], d[96];
    if (!b.ready || b.percent < 0) {
        snprintf(a, sizeof a, "Reading the battery...");
        d[0] = 0;
    } else {
        if (b.charging) snprintf(a, sizeof a, "%d%%, charging from USB", b.percent);
        else if (b.usb) snprintf(a, sizeof a, "%d%%, %s", b.percent, b.full ? "full, on USB power" : "on USB power");
        else if (b.minutes_left > 0) snprintf(a, sizeof a, "%d%%, about %d h %02d min left", b.percent, b.minutes_left / 60, b.minutes_left % 60);
        else snprintf(a, sizeof a, "%d%% on battery", b.percent);
        snprintf(d, sizeof d, "%.2f V \xc2\xb7 %d mA %s", b.mv / 1000.0, b.ma < 0 ? -b.ma : b.ma, b.ma < 0 ? "in" : "out");
    }
    ui_usage_set(E.bar, b.percent > 0 ? b.percent * 10 : 0, 0);
    lv_label_set_text(E.state, a);
    lv_label_set_text(E.detail, d);
}
static void energy_gone(lv_event_t *e) { lv_timer_delete(lv_event_get_user_data(e)); memset(&E, 0, sizeof E); }
static void on_sleep_after(lv_event_t *e)
{
    int i = ui_popup_get(lv_event_get_current_target_obj(e));
    plat_setting_set("sleep_min", SLEEP_MIN[LV_CLAMP(0, i, 5)]);
}
static void on_sleep_now(lv_event_t *e) { (void)e; desk_sleep(); }
static void energy_build(void)
{
    lv_obj_t *b = panel_window(P_ENERGY, 360, 230);
    lv_obj_t *g = ui_group(b, "Battery", false);
    lv_obj_t *r = hrow(g, 8);
    E.bar = ui_usage(r, 200);
    E.state = ui_label(g, "", T5F_BODY, C_INK);
    E.detail = ui_label(g, "", T5F_META, C_INK2);
    g = ui_group(b, "Sleep", false);
    wm_item_t it[6];
    memset(it, 0, sizeof it);
    static const char *const L[] = { "1 minute", "2 minutes", "5 minutes", "10 minutes", "30 minutes", "Never" };
    int cur = plat_setting_get("sleep_min", 5), sel = 2;
    for (int i = 0; i < 6; i++) { it[i].label = L[i]; if (SLEEP_MIN[i] == cur) sel = i; }
    lv_obj_t *slot = ui_labeled(g, "Display sleeps after:", 140);
    ui_popup(slot, it, 6, sel, 130, on_sleep_after, NULL);
    lv_obj_t *hint = ui_label(g, "Not while something is recording or playing.", T5F_META, C_INK2);
    lv_obj_set_width(hint, LV_PCT(100));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *br = hrow(g, 8);
    ui_button(br, "Sleep Now", false, on_sleep_now, NULL);
    ui_label(br, "A tap or a key wakes it.", T5F_META, C_INK2);
    lv_timer_t *t = lv_timer_create(energy_paint, 1000, NULL);
    lv_obj_add_event_cb(E.bar, energy_gone, LV_EVENT_DELETE, t);
    energy_paint(NULL);
}

/* Sound */
static void on_vol(lv_event_t *e)
{
    int v = ui_slider_get(lv_event_get_current_target_obj(e));
    plat_set_volume(v);
    plat_setting_set("volume", v);
}
static void on_vol_done(lv_event_t *e) { (void)e; plat_sound("volume"); }    /* a sample at the new level */
static void on_sounds(lv_event_t *e) { plat_setting_set("sounds", ui_check_get(lv_event_get_current_target_obj(e))); }
/* where the sound goes: the 3.5 mm jack switches it (the driver does that; this just says so) */
static void out_tick(lv_timer_t *t)
{
    lv_obj_t *l = lv_timer_get_user_data(t);
    lv_label_set_text(l, plat_headphones() ? "Headphones (plugged into the 3.5 mm jack)" : "Built-in speaker (plug in headphones to switch)");
}
static void out_gone(lv_event_t *e) { lv_timer_delete(lv_event_get_user_data(e)); }
static void sound_build(void)
{
    lv_obj_t *b = panel_window(P_SOUND, 320, 190);
    lv_obj_t *g = ui_group(b, "Volume", false);
    lv_obj_t *r = hrow(g, 6);
    wm_icon(r, "speaker", 14);
    lv_obj_t *sl = ui_slider(r, 200, 0, 100, plat_setting_get("volume", 60), 8, true, on_vol, NULL);
    lv_obj_add_event_cb(sl, on_vol_done, LV_EVENT_RELEASED, NULL);
    wm_icon(r, "speaker", 20);
    g = ui_group(b, "Output", false);
    lv_obj_t *out = ui_label(g, "", T5F_BODY, C_INK);
    lv_timer_t *t = lv_timer_create(out_tick, 1000, out);
    lv_obj_add_event_cb(out, out_gone, LV_EVENT_DELETE, t);
    out_tick(t);
    g = ui_group(b, "Interface", false);
    ui_check(g, "Play interface sounds", plat_setting_get("sounds", 1), on_sounds, NULL);
}

/* Date & Time */
typedef struct { lv_obj_t *time_lab; int part; lv_obj_t *seg[3]; } dt_t;
static dt_t s_dt;
static void dt_paint(void)
{
    int y, mo, d, h, mi;
    if (!plat_time_local(&y, &mo, &d, &h, &mi)) { y = 2026; mo = 1; d = 1; h = 12; mi = 0; }
    bool h24 = plat_setting_get("h24", 0);
    char b[16];
    if (h24) snprintf(b, sizeof b, "%02d", h); else snprintf(b, sizeof b, "%d", h % 12 ? h % 12 : 12);
    lv_label_set_text(s_dt.seg[0], b);
    snprintf(b, sizeof b, "%02d", mi);
    lv_label_set_text(s_dt.seg[1], b);
    lv_label_set_text(s_dt.seg[2], h24 ? "" : h < 12 ? "AM" : "PM");
    for (int i = 0; i < 3; i++) {
        bool on = i == s_dt.part;
        lv_obj_set_style_bg_opa(s_dt.seg[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    }
}
static void dt_seg_click(lv_event_t *e) { s_dt.part = (int)(intptr_t)lv_event_get_user_data(e); dt_paint(); }
static void dt_arrows(lv_event_t *e)
{
    int dir = *(int *)lv_event_get_param(e), y, mo, d, h, mi;
    if (!plat_time_local(&y, &mo, &d, &h, &mi)) { y = 2026; mo = 1; d = 1; h = 12; mi = 0; }
    if (s_dt.part == 0) h = (h + dir + 24) % 24;
    else if (s_dt.part == 1) mi = (mi + dir + 60) % 60;
    else h = (h + 12) % 24;
    plat_time_set_local(y, mo, d, h, mi);
    dt_paint();
}
static void on_h24(lv_event_t *e) { plat_setting_set("h24", ui_check_get(lv_event_get_current_target_obj(e))); dt_paint(); }
static void on_tz(lv_event_t *e) { plat_tz_set(ui_popup_get(lv_event_get_current_target_obj(e))); dt_paint(); }
/* temperatures everywhere (charts, Data Logger, alerts, logs, Web Sharing, the thermal camera): tsdb.h */
static void on_temp_unit(lv_event_t *e)
{
    bool f = ui_popup_get(lv_event_get_current_target_obj(e)) == 1;
    plat_setting_set("temp_f", f);
    tsdb_set_fahrenheit(f);
}
static void datetime_build(void)
{
    lv_obj_t *b = panel_window(P_DATETIME, 330, 270);
    lv_obj_t *g = ui_group(b, "Current time", false);
    lv_obj_t *r = hrow(g, 6);
    lv_obj_t *f = lv_obj_create(r);
    lv_obj_remove_style_all(f);
    lv_obj_set_size(f, PT(96), PT(22));
    lv_obj_set_style_bg_color(f, lv_color_hex(C_HI), 0);
    lv_obj_set_style_bg_opa(f, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(f, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(f, ui_hair(), 0);
    lv_obj_set_style_outline_color(f, lv_color_hex(C_THUMB), 0);
    lv_obj_set_style_outline_width(f, PT(2), 0);
    ui_flex(f, LV_FLEX_FLOW_ROW, 2, 0);
    lv_obj_set_style_pad_left(f, PT(6), 0);
    lv_obj_set_flex_align(f, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    for (int i = 0; i < 3; i++) {
        if (i == 1) ui_label(f, ":", T5F_BODY, C_INK);
        s_dt.seg[i] = ui_label(f, "", T5F_BODY, C_INK);
        lv_obj_set_style_bg_color(s_dt.seg[i], lv_color_hex(0xccccff), 0);
        lv_obj_set_style_pad_hor(s_dt.seg[i], PT(1), 0);
        lv_obj_add_flag(s_dt.seg[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(s_dt.seg[i], PT(6));
        lv_obj_add_event_cb(s_dt.seg[i], dt_seg_click, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        if (i == 1) lv_obj_set_style_margin_right(s_dt.seg[i], PT(4), 0);
    }
    lv_obj_t *la = ui_little_arrows(r, dt_arrows, NULL);
    wm_help(la, "Little arrows", "Tap a part of the time, then step it up or down. Hold to repeat.");
    ui_check(r, "24-hour clock", plat_setting_get("h24", 0), on_h24, NULL);
    g = ui_group(b, "Time zone", false);
    int nz = LV_MIN(plat_tz_count(), 24);
    wm_item_t zones[24];
    memset(zones, 0, sizeof zones);
    for (int i = 0; i < nz; i++) zones[i].label = plat_tz_name(i);
    lv_obj_t *slot = ui_labeled(g, "Zone:", 50);
    int cur = plat_tz_current();
    ui_popup(slot, zones, nz, cur < 0 ? 0 : cur, 200, on_tz, NULL);
    g = ui_group(b, "Units", false);
    static const char *const TU[] = { "Celsius (\xc2\xb0""C)", "Fahrenheit (\xc2\xb0""F)" };
    wm_item_t tu[2];
    memset(tu, 0, sizeof tu);
    for (int i = 0; i < 2; i++) tu[i].label = TU[i];
    slot = ui_labeled(g, "Temperature:", 96);
    lv_obj_t *tp = ui_popup(slot, tu, 2, tsdb_fahrenheit() ? 1 : 0, 160, on_temp_unit, NULL);
    wm_help(tp, "Temperature", "How every temperature is shown: charts, the Data Logger and its logs, alerts, Web Sharing and the thermal camera.");
    s_dt.part = 0;
    dt_paint();
}

/* Touch & Keyboard */
static void on_lock(lv_event_t *e) { (void)e; wm_set_touch_lock(true); }
static void touch_build(void)
{
    lv_obj_t *b = panel_window(P_TOUCH, 330, 200);
    lv_obj_t *g = ui_group(b, "Touch lock", false);
    lv_obj_t *r = hrow(g, 12);
    ui_button(r, "Lock Touch Now", false, on_lock, NULL);
    ui_label(r, "Unlock with Ctrl L", T5F_BODY, C_INK2);
    g = ui_group(b, "Keyboard", false);
    lv_obj_t *t = ui_label(g, "Ctrl W closes a window, Ctrl M collapses it, Ctrl Tab moves to the next one. "
                              "Esc cancels; Enter presses the default button.", T5F_BODY, C_INK);
    lv_obj_set_width(t, LV_PCT(100));
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
}

/* Network: Wi-Fi on or off, the networks in range, joining one (a password sheet for a new
 * secured network), forgetting a saved one. Refreshes twice a second while open. */
#define NET_ROWS 16
static PSRAM_BSS struct {
    lv_obj_t *on, *state, *detail, *list, *rows[NET_ROWS], *join, *forget, *rescan, *ant;
    plat_wifi_ap_t ap[NET_ROWS];
    int n, sel;
    char sig[NET_ROWS * 40];                 /* what the list shows, to rebuild only on change */
    lv_timer_t *tick;
    wm_win_t *pw;                            /* the password sheet */
    lv_obj_t *pw_field, *pw_remember;
    char pw_ssid[33], watch[33];             /* a join started here: tell if it fails */
    bool watching, watch_seen;               /* seen it reach "joining" (so an old error isn't this one's) */
} N;

static const char *const NET_OK[] = { "OK" };
static int bars_of(int rssi) { return rssi > -55 ? 4 : rssi > -67 ? 3 : rssi > -78 ? 2 : 1; }
static void bars_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int n = (int)(intptr_t)lv_obj_get_user_data(o), w = (a.x2 - a.x1 + 1) / 4;
    for (int i = 0; i < 4; i++) {
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.bg_color = lv_color_hex(i < n ? C_INK : 0xa0a0a0);
        lv_area_t r = { a.x1 + i * w, a.y2 - (a.y2 - a.y1) * (i + 1) / 4, a.x1 + i * w + w - PT(1) - 1, a.y2 };
        lv_draw_rect(l, &d, &r);
    }
}
static lv_obj_t *signal_bars(lv_obj_t *parent, int rssi)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(o, PT(16), PT(11));
    lv_obj_set_user_data(o, (void *)(intptr_t)bars_of(rssi));
    lv_obj_add_event_cb(o, bars_draw, LV_EVENT_DRAW_MAIN, NULL);
    return o;
}
static void net_paint_sel(void)
{
    plat_wifi_status_t s;
    plat_wifi_status(&s);
    for (int i = 0; i < N.n; i++) {
        bool on = i == N.sel;
        lv_obj_set_style_bg_opa(N.rows[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        for (uint32_t k = 0; k < lv_obj_get_child_count(N.rows[i]); k++) {
            lv_obj_t *c = lv_obj_get_child(N.rows[i], k);
            if (lv_obj_check_type(c, &lv_label_class)) lv_obj_set_style_text_color(c, lv_color_hex(C_INK), 0);   /* black on the light highlight */
        }
    }
    bool have = N.sel >= 0 && N.sel < N.n;
    bool joined = have && s.state == PW_CONNECTED && !strcmp(s.ssid, N.ap[N.sel].ssid);
    lv_obj_t *jl = lv_obj_get_child(N.join, 0);
    if (jl) lv_label_set_text(jl, joined ? "Disconnect" : "Join...");
    if (have && !joined) lv_obj_remove_state(N.join, LV_STATE_DISABLED); else if (!joined) lv_obj_add_state(N.join, LV_STATE_DISABLED);
    if (joined) lv_obj_remove_state(N.join, LV_STATE_DISABLED);
    if (have && N.ap[N.sel].saved) lv_obj_remove_state(N.forget, LV_STATE_DISABLED); else lv_obj_add_state(N.forget, LV_STATE_DISABLED);
}
static void net_row_click(lv_event_t *e) { N.sel = (int)(intptr_t)lv_event_get_user_data(e); net_paint_sel(); }
static void net_rebuild(void)
{
    plat_wifi_ap_t ap[NET_ROWS];
    int n = plat_wifi_results(ap, NET_ROWS);
    char sig[sizeof N.sig];
    size_t o = 0;
    sig[0] = 0;
    for (int i = 0; i < n && o < sizeof sig - 40; i++) o += snprintf(sig + o, sizeof sig - o, "%s|%d|%d;", ap[i].ssid, ap[i].saved, bars_of(ap[i].rssi));
    if (n == N.n && !strcmp(sig, N.sig)) return;
    char keep[33] = "";
    if (N.sel >= 0 && N.sel < N.n) snprintf(keep, sizeof keep, "%s", N.ap[N.sel].ssid);
    memcpy(N.ap, ap, sizeof ap[0] * n);
    N.n = n;
    snprintf(N.sig, sizeof N.sig, "%s", sig);
    lv_obj_clean(N.list);
    N.sel = -1;
    if (!n) {
        ui_label(N.list, plat_wifi_scanning() ? "Looking for networks..." : "No networks found.", T5F_BODY, C_INK2);
    }
    for (int i = 0; i < n; i++) {
        lv_obj_t *r = lv_obj_create(N.list);
        lv_obj_remove_style_all(r);
        lv_obj_set_size(r, LV_PCT(100), PT(22));
        lv_obj_set_style_bg_color(r, lv_color_hex(C_THUMB), 0);
        ui_flex(r, LV_FLEX_FLOW_ROW, 8, 0);
        lv_obj_set_style_pad_hor(r, PT(6), 0);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(r, net_row_click, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        signal_bars(r, ap[i].rssi);
        lv_obj_t *nm = ui_label(r, ap[i].ssid, T5F_BODY, C_INK);
        lv_obj_set_flex_grow(nm, 1);
        lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_DOTS);
        if (ap[i].saved) ui_label(r, "Saved", T5F_META, C_INK2);
        if (ap[i].secured) { lv_obj_t *ic = wm_icon(r, "lock", 12); lv_obj_remove_flag(ic, LV_OBJ_FLAG_CLICKABLE); }
        N.rows[i] = r;
        if (!strcmp(ap[i].ssid, keep)) N.sel = i;
    }
    net_paint_sel();
}
static void net_status_paint(void)
{
    plat_wifi_status_t s;
    plat_wifi_status(&s);
    ui_check_set(N.on, s.enabled);
    char a[80], b[96];
    switch (s.state) {
    case PW_OFF: snprintf(a, sizeof a, "Wi-Fi is off"); b[0] = 0; break;
    case PW_STARTING: snprintf(a, sizeof a, "Starting Wi-Fi..."); b[0] = 0; break;
    case PW_CONNECTING: snprintf(a, sizeof a, "Joining %s...", s.ssid); b[0] = 0; break;
    case PW_CONNECTED:
        snprintf(a, sizeof a, "Connected to %s", s.ssid);
        snprintf(b, sizeof b, "%s \xc2\xb7 %s signal%s", s.ip, bars_of(s.rssi) >= 3 ? "strong" : bars_of(s.rssi) == 2 ? "fair" : "weak",
                 s.time_synced ? " \xc2\xb7 clock set from the network" : "");
        break;
    case PW_FAILED: snprintf(a, sizeof a, "The Wi-Fi radio isn't answering"); snprintf(b, sizeof b, "Trying again shortly."); break;
    default: snprintf(a, sizeof a, "Not connected"); snprintf(b, sizeof b, "%s", s.error[0] ? s.error : "Choose a network below."); break;
    }
    lv_label_set_text(N.state, a);
    lv_label_set_text(N.detail, b);
    /* a join started here that failed: say so once */
    if (N.watching && (s.state == PW_CONNECTING || s.state == PW_CONNECTED)) N.watch_seen = true;
    if (N.watching && strcmp(s.ssid, N.watch) == 0 && s.state == PW_CONNECTED) N.watching = false;
    else if (N.watching && N.watch_seen && s.state == PW_IDLE && s.error[0]) {
        N.watching = false;
        char t[96];
        snprintf(t, sizeof t, "Couldn't join \"%s\".", N.watch);
        wm_alert_kind(WM_STOP, t, !strcmp(s.error, "Wrong password") ? "The password wasn't accepted. Check it and try again." : s.error,
                      NET_OK, 1, 0, NULL, NULL);
    }
}
static void net_tick(lv_timer_t *t) { (void)t; if (!s_panel[P_NETWORK]) return; net_status_paint(); net_rebuild(); }
static void net_closed_hook(void)
{
    if (N.tick) lv_timer_delete(N.tick);
    if (N.pw) wm_close(N.pw);
    memset(&N, 0, sizeof N);
}
static void on_wifi_on(lv_event_t *e)
{
    bool on = ui_check_get(lv_event_get_current_target_obj(e));
    plat_wifi_enable(on);
    if (on) plat_wifi_scan();
}
static void on_rescan(lv_event_t *e) { (void)e; plat_wifi_scan(); }
/* The external antenna: only after a warning, since with nothing on the connector the radio
 * barely reaches anything. Turning it back off needs no question. */
static void ant_answer(int b, void *arg)
{
    (void)arg;
    bool ext = b == 1;
    if (ext) { plat_setting_set("wifi_ext_ant", 1); plat_wifi_antenna(true); }
    if (N.ant) ui_check_set(N.ant, ext);           /* the panel may have closed meanwhile */
}
static void on_ant(lv_event_t *e)
{
    lv_obj_t *c = lv_event_get_current_target_obj(e);
    if (!ui_check_get(c)) { plat_setting_set("wifi_ext_ant", 0); plat_wifi_antenna(false); return; }
    ui_check_set(c, false);                          /* stays off until the warning is answered */
    static const char *const btns[] = { "Cancel", "Use External" };
    wm_alert_kind(WM_CAUTION, "Is an external antenna attached?",
                  "Only turn this on with an antenna screwed onto the Tab5's antenna connector. Without one, "
                  "Wi-Fi and Bluetooth will barely reach anything, and the radio sends its power into an open connector.",
                  btns, 2, 0, ant_answer, NULL);
}
static void start_join(const char *ssid, const char *pass, bool remember)
{
    plat_wifi_join(ssid, pass, remember);
    snprintf(N.watch, sizeof N.watch, "%s", ssid);
    N.watching = true;
    N.watch_seen = false;
}
static void pw_closed(wm_win_t *w) { (void)w; N.pw = NULL; N.pw_field = NULL; }
static void pw_cancel(lv_event_t *e) { (void)e; if (N.pw) wm_close(N.pw); }
static void pw_join(lv_event_t *e)
{
    (void)e;
    if (!N.pw) return;
    const char *p = lv_textarea_get_text(N.pw_field);
    if (strlen(p) < 8) { wm_alert_kind(WM_CAUTION, "That password is too short.", "Wi-Fi passwords have at least 8 characters.", NET_OK, 1, 0, NULL, NULL); return; }
    start_join(N.pw_ssid, p, ui_check_get(N.pw_remember));
    wm_close(N.pw);                       /* the field (and the password) goes with it */
}
static void password_sheet(const char *ssid)
{
    if (N.pw) wm_close(N.pw);
    snprintf(N.pw_ssid, sizeof N.pw_ssid, "%s", ssid);
    char t[64];
    snprintf(t, sizeof t, "Join %s", ssid);
    wm_win_cfg_t c = { .title = t, .x = -1, .w = 340, .h = 170, .app_name = "Control Panels", .on_close = pw_closed };
    N.pw = wm_window(&c);
    lv_obj_t *col = column(wm_content(N.pw), 8, 12);
    lv_obj_t *top = hrow(col, 12);
    wm_icon(top, "lock", 32);
    char m[96];
    snprintf(m, sizeof m, "\"%s\" needs a password.", ssid);
    lv_obj_t *ml = ui_label(top, m, T5F_UI, C_INK);
    lv_obj_set_width(ml, PT(250));
    lv_label_set_long_mode(ml, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *slot = ui_labeled(col, "Password:", 70);
    N.pw_field = ui_secret_field(slot, 220);
    lv_obj_add_event_cb(N.pw_field, pw_join, LV_EVENT_READY, NULL);     /* Enter in the field joins */
    lv_group_t *g = lv_group_get_default();
    if (g) { lv_group_add_obj(g, N.pw_field); lv_group_focus_obj(N.pw_field); }
    N.pw_remember = ui_check(col, "Remember this network", true, NULL, NULL);
    lv_obj_t *br = lv_obj_create(col);
    lv_obj_remove_style_all(br);
    lv_obj_set_size(br, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(br, LV_FLEX_FLOW_ROW, 12, 0);
    lv_obj_set_flex_align(br, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    ui_button(br, "Cancel", false, pw_cancel, NULL);
    ui_button(br, "Join", true, pw_join, NULL);
    wm_fit_height(N.pw);
}
static void on_join(lv_event_t *e)
{
    (void)e;
    if (N.sel < 0 || N.sel >= N.n) return;
    const plat_wifi_ap_t *a = &N.ap[N.sel];
    plat_wifi_status_t s;
    plat_wifi_status(&s);
    if (s.state == PW_CONNECTED && !strcmp(s.ssid, a->ssid)) { plat_wifi_leave(); return; }
    if (a->saved) start_join(a->ssid, NULL, false);
    else if (!a->secured) start_join(a->ssid, "", false);
    else password_sheet(a->ssid);
}
static void forget_answer(int b, void *arg) { (void)arg; if (b == 1 && N.sel >= 0 && N.sel < N.n) { plat_wifi_forget(N.ap[N.sel].ssid); N.sig[0] = 0; N.n = -1; } }
static void on_forget(lv_event_t *e)
{
    (void)e;
    if (N.sel < 0 || N.sel >= N.n) return;
    static const char *const btns[] = { "Cancel", "Forget" };
    char t[80];
    snprintf(t, sizeof t, "Forget \"%s\"?", N.ap[N.sel].ssid);
    wm_alert_kind(WM_CAUTION, t, "Bench OS won't join it again until you enter its password.", btns, 2, 0, forget_answer, NULL);
}
static void network_build(void)
{
    lv_obj_t *b = panel_window(P_NETWORK, 420, 340);
    lv_obj_t *g = ui_group(b, "Wi-Fi", false);
    lv_obj_t *r = hrow(g, 14);
    lv_obj_set_width(r, LV_PCT(100));
    N.on = ui_check(r, "On", true, on_wifi_on, NULL);
    lv_obj_t *st = column(r, 2, 0);
    lv_obj_set_flex_grow(st, 1);
    lv_obj_set_width(st, LV_SIZE_CONTENT);
    N.state = ui_label(st, "", T5F_UI, C_INK);
    N.detail = ui_label(st, "", T5F_META, C_INK2);
    N.ant = ui_check(g, "Use the external antenna", plat_setting_get("wifi_ext_ant", 0), on_ant, NULL);
    wm_help(N.ant, "External antenna", "Sends Wi-Fi and Bluetooth through the antenna connector instead of the built-in antenna. "
                                       "Only for when an external antenna is attached.");
    g = ui_group(b, "Networks", false);
    lv_obj_t *box = lv_obj_create(g);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, LV_PCT(100), PT(110));
    lv_obj_set_style_bg_color(box, lv_color_hex(C_HI), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(box, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(box, ui_hair(), 0);
    N.list = ui_scrollview(box, false);
    ui_flex(N.list, LV_FLEX_FLOW_COLUMN, 0, 2);
    lv_obj_t *br = lv_obj_create(g);
    lv_obj_remove_style_all(br);
    lv_obj_set_size(br, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(br, LV_FLEX_FLOW_ROW, 12, 0);
    lv_obj_set_flex_align(br, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    N.rescan = ui_button(br, "Scan Again", false, on_rescan, NULL);
    lv_obj_t *sp = lv_obj_create(br);
    lv_obj_remove_style_all(sp);
    lv_obj_set_flex_grow(sp, 1);
    N.forget = ui_button(br, "Forget", false, on_forget, NULL);
    N.join = ui_button(br, "Join...", true, on_join, NULL);
    wm_help(N.join, "Join", "Joins the network chosen above. A new secured network asks for its password first.");
    N.sel = -1;
    N.n = -1;
    plat_wifi_scan();
    net_status_paint();
    net_rebuild();
    N.tick = lv_timer_create(net_tick, 500, NULL);
}

static void panels_open(const char *arg)
{
    int p = P_APPEARANCE;
    for (int i = 0; arg && i < P_N; i++) if (!strcmp(arg, PANEL_ID[i])) p = i;
    if (s_panel[p]) { wm_focus(s_panel[p]); return; }
    switch (p) {
    case P_APPEARANCE: appearance_build(); break;
    case P_DATETIME: datetime_build(); break;
    case P_DISPLAY: display_build(); break;
    case P_SOUND: sound_build(); break;
    case P_NETWORK: network_build(); break;
    case P_ENERGY: energy_build(); break;
    default: touch_build(); break;
    }
    if (s_panel[p]) wm_fit_height(s_panel[p]);
}
static const app_t PANELS = { "panels", "Control Panels", "panels", panels_open, false };
void app_panels_register(void) { app_register(&PANELS); }

/* The submenu under the system menu. */
static void open_panel(void *arg) { app_open("panels", arg); }
static const wm_item_t PANEL_ITEMS[] = {
    { "Appearance", NULL, open_panel, (void *)"appearance" },
    { "Date & Time", NULL, open_panel, (void *)"datetime" },
    { "Display", NULL, open_panel, (void *)"display" },
    { "Energy", NULL, open_panel, (void *)"energy" },
    { "Network", NULL, open_panel, (void *)"network" },
    { "Sound", NULL, open_panel, (void *)"sound" },
    { "Touch & Keyboard", NULL, open_panel, (void *)"touch" },
};
const wm_menu_t PANELS_MENU = { "Control Panels", PANEL_ITEMS, 7 };

/* ---- Notes: a plain-text editor; opens text files from Files ----------------------------- */
typedef struct { char path[192]; lv_obj_t *ta; wm_item_t file[4]; wm_menu_t menus[1]; } note_t;
static void note_save(void *a)
{
    note_t *n = a;
    if (!n->path[0]) {
        char real[220];
        plat_path("/data/notes", real, sizeof real);
        plat_mkdir(real);
        for (int k = 1; k < 100; k++) {
            snprintf(n->path, sizeof n->path, "/data/notes/note %d.txt", k);
            plat_path(n->path, real, sizeof real);
            FILE *t = fopen(real, "r");
            if (!t) break;
            fclose(t);
        }
    }
    char real[220];
    plat_path(n->path, real, sizeof real);
    FILE *f = fopen(real, "w");
    static const char *const ok[] = { "OK" };
    if (!f) { wm_alert_kind(WM_STOP, "The note couldn't be saved.", "The disk may be full, or the card was removed.", ok, 1, 0, NULL, NULL); return; }
    fputs(lv_textarea_get_text(n->ta), f);
    fclose(f);
    plat_sound("click");
}
static void note_close(void *a) { (void)a; wm_close(wm_active()); }
static const char *const TEXT_EXTS[] = { "txt", "md", "csv", "log", "lua", NULL };
static void notes_open(const char *arg);
static void note_chosen(const char *path, void *arg) { (void)arg; notes_open(path); }
static void note_open_dlg(void *a) { (void)a; ui_open_dialog("Open a Note", "Notes", "/data", TEXT_EXTS, note_chosen, NULL); }
static void note_key(wm_win_t *w, uint32_t key, uint8_t mods)
{
    (void)mods;
    if (key == 's' || key == 'S') note_save(wm_user(w));
    else if (key == 'o' || key == 'O') note_open_dlg(NULL);
}
static void note_closed(wm_win_t *w) { lv_free(wm_user(w)); }
static void notes_open(const char *arg)
{
    note_t *n = lv_malloc_zeroed(sizeof *n);
    const char *title = "Notes";
    if (arg && *arg == '/') { snprintf(n->path, sizeof n->path, "%s", arg); const char *s = strrchr(arg, '/'); title = s ? s + 1 : arg; }
    n->file[0] = (wm_item_t){ .label = "Open...", .shortcut = "Ctrl O", .fn = note_open_dlg, .arg = n };
    n->file[1] = (wm_item_t){ .label = "Save", .shortcut = "Ctrl S", .fn = note_save, .arg = n };
    n->file[2] = (wm_item_t){ 0 };
    n->file[3] = (wm_item_t){ .label = "Close Window", .shortcut = "Ctrl W", .fn = note_close, .arg = n };
    n->menus[0] = (wm_menu_t){ "File", n->file, 4 };
    wm_win_cfg_t c = { .title = title, .x = -1, .w = 300, .h = 190, .resizable = true, .app_name = "Notes",
                       .menus = n->menus, .menu_count = 1, .on_key = note_key, .on_close = note_closed, .user = n };
    wm_win_t *w = wm_window(&c);
    lv_obj_t *ta = lv_textarea_create(wm_content(w));
    n->ta = ta;
    if (n->path[0]) {
        char real[220];
        plat_path(n->path, real, sizeof real);
        FILE *f = fopen(real, "r");
        if (f) {
            char *buf = plat_realloc(NULL, 16384);          /* PSRAM, not internal RAM */
            if (buf) {
                size_t len = fread(buf, 1, 16383, f);
                buf[len] = 0;
                lv_textarea_set_text(ta, buf);
                plat_realloc(buf, 0);
            }
            fclose(f);
        }
    }
    lv_obj_set_size(ta, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(ta, lv_color_hex(C_HI), 0);
    lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(ta, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(ta, ui_hair(), 0);
    lv_obj_set_style_radius(ta, 0, 0);
    lv_obj_set_style_pad_all(ta, PT(4), 0);
    lv_obj_set_style_text_font(ta, ui_font(T5F_BODY), 0);
    lv_obj_set_style_text_color(ta, lv_color_hex(C_INK), 0);
    lv_obj_set_style_bg_color(ta, lv_color_hex(C_INK), LV_PART_CURSOR);
    lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, LV_PART_CURSOR);
    lv_obj_set_style_width(ta, PT(1), LV_PART_CURSOR);
    lv_obj_set_style_bg_color(ta, lv_color_hex(0xccccff), LV_PART_SELECTED);
    lv_obj_set_style_text_color(ta, lv_color_hex(C_DIM), LV_PART_TEXTAREA_PLACEHOLDER);
    ui_scrollbar_style(ta);
    lv_textarea_set_placeholder_text(ta, "Type on the keyboard...");
    lv_group_t *g = lv_group_get_default();
    if (g) { lv_group_add_obj(g, ta); lv_group_focus_obj(ta); }
    lv_obj_add_state(ta, LV_STATE_FOCUSED);
}
static const app_t NOTES = { "notes", "Notes", "doc", notes_open, APP_ACCESSORY };
void app_notes_register(void) { app_register(&NOTES); }
