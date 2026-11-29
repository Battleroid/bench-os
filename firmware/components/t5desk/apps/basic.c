// Built-in apps: About, the control panels (each its own small window, chosen from the
// system menu's Control Panels submenu; changes apply at once), and Notes.
#include <stdio.h>
#include <string.h>
#include "t5desk/app.h"
#include "t5desk/plat.h"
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
static wm_win_t *s_about;
static void about_closed(wm_win_t *w) { (void)w; s_about = NULL; }
static void about_open(const char *arg)
{
    (void)arg;
    if (s_about) { wm_focus(s_about); return; }
    wm_win_cfg_t c = { .title = "About Bench OS", .x = -1, .w = 330, .h = 170, .app_name = "Desktop", .on_close = about_closed };
    s_about = wm_window(&c);
    lv_obj_t *b = wm_content(s_about);
    ui_flex(b, LV_FLEX_FLOW_ROW, 14, 12);
    wm_icon(b, "bench", 64);
    lv_obj_t *col = lv_obj_create(b);
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    ui_flex(col, LV_FLEX_FLOW_COLUMN, 4, 0);
    ui_label(col, "Bench OS", T5F_HERO, C_INK);
    ui_label(col, "version 0.5.0 · Lua 5.4", T5F_META, C_INK2);
    ui_label(col, "M5Stack Tab5 \xc2\xb7 ESP32-P4", T5F_META, C_INK2);
    ui_label(col, "LVGL 9.6 \xc2\xb7 drivers from tab5os (Apache-2.0)", T5F_META, C_INK2);
}
static const app_t ABOUT = { "about", "About Bench OS", "bench", about_open, false };
void app_about_register(void) { app_register(&ABOUT); }

/* ---- control panels ------------------------------------------------------------------ */
enum { P_APPEARANCE, P_DATETIME, P_DISPLAY, P_SOUND, P_TOUCH, P_N };
static const char *const PANEL_ID[P_N] = { "appearance", "datetime", "display", "sound", "touch" };
static const char *const PANEL_TITLE[P_N] = { "Appearance", "Date & Time", "Display", "Sound", "Touch & Keyboard" };
static wm_win_t *s_panel[P_N];

static void panel_closed(wm_win_t *w)
{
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
static void appearance_build(void)
{
    lv_obj_t *b = panel_window(P_APPEARANCE, 340, 210);
    lv_obj_t *g = ui_group(b, "Desktop", false);
    wm_item_t walls[4];
    memset(walls, 0, sizeof walls);
    for (int i = 0; i < 4; i++) { walls[i].label = WALL_NAMES[i]; walls[i].swatch = WM_SWATCH(WALL_SW[i]); }
    lv_obj_t *slot = ui_labeled(g, "Wallpaper:", 80);
    lv_obj_t *pw = ui_popup(slot, walls, 4, plat_setting_get("wall", 0), 170, on_wall, NULL);
    wm_help(pw, "Wallpaper", "The pattern behind every window.");
    ui_caption(g, "fills the desktop behind every window", 85);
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

/* Sound */
static void on_vol(lv_event_t *e)
{
    int v = ui_slider_get(lv_event_get_current_target_obj(e));
    plat_set_volume(v);
    plat_setting_set("volume", v);
}
static void on_vol_done(lv_event_t *e) { (void)e; plat_sound("alert"); }    /* a sample at the new level */
static void on_sounds(lv_event_t *e) { plat_setting_set("sounds", ui_check_get(lv_event_get_current_target_obj(e))); }
static void sound_build(void)
{
    lv_obj_t *b = panel_window(P_SOUND, 320, 190);
    lv_obj_t *g = ui_group(b, "Volume", false);
    lv_obj_t *r = hrow(g, 6);
    wm_icon(r, "speaker", 14);
    lv_obj_t *sl = ui_slider(r, 200, 0, 100, plat_setting_get("volume", 60), 8, true, on_vol, NULL);
    lv_obj_add_event_cb(sl, on_vol_done, LV_EVENT_RELEASED, NULL);
    wm_icon(r, "speaker", 20);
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
static void datetime_build(void)
{
    lv_obj_t *b = panel_window(P_DATETIME, 330, 210);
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
    { "Sound", NULL, open_panel, (void *)"sound" },
    { "Touch & Keyboard", NULL, open_panel, (void *)"touch" },
};
const wm_menu_t PANELS_MENU = { "Control Panels", PANEL_ITEMS, 5 };

/* ---- Notes: a plain-text editor; opens text files from Files ----------------------------- */
typedef struct { char path[192]; lv_obj_t *ta; wm_item_t file[3]; wm_menu_t menus[1]; } note_t;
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
static void note_key(wm_win_t *w, uint32_t key, uint8_t mods) { (void)mods; if (key == 's' || key == 'S') note_save(wm_user(w)); }
static void note_closed(wm_win_t *w) { lv_free(wm_user(w)); }
static void notes_open(const char *arg)
{
    note_t *n = lv_malloc_zeroed(sizeof *n);
    const char *title = "Notes";
    if (arg && *arg == '/') { snprintf(n->path, sizeof n->path, "%s", arg); const char *s = strrchr(arg, '/'); title = s ? s + 1 : arg; }
    n->file[0] = (wm_item_t){ .label = "Save", .shortcut = "Ctrl S", .fn = note_save, .arg = n };
    n->file[1] = (wm_item_t){ 0 };
    n->file[2] = (wm_item_t){ .label = "Close Window", .shortcut = "Ctrl W", .fn = note_close, .arg = n };
    n->menus[0] = (wm_menu_t){ "File", n->file, 3 };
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
static const app_t NOTES = { "notes", "Notes", "doc", notes_open, true };
void app_notes_register(void) { app_register(&NOTES); }
