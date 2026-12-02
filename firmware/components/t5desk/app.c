// App registry and desktop start-up.
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include "t5desk/app.h"
#include "t5desk/alerts.h"
#include "t5desk/lrt.h"
#include "t5desk/mesh.h"
#include "t5desk/rec.h"
#include "t5desk/sensorfile.h"
#include "t5desk/plat.h"
#include "t5desk/tsdb.h"
#include "t5desk/theme.h"
#include "t5desk/wm.h"
#include "src/misc/lv_text_private.h"   /* lv_text_get_width, for tile names */
#include "t5desk/widgets.h"

#define MAX_APPS 64
static const app_t *s_apps[MAX_APPS];
static int s_n;

void app_register(const app_t *a)
{
    for (int i = 0; i < s_n; i++) if (!strcmp(s_apps[i]->id, a->id)) { s_apps[i] = a; return; }
    if (s_n < MAX_APPS) s_apps[s_n++] = a;
}

bool app_open(const char *id, const char *arg)
{
    for (int i = 0; i < s_n; i++)
        if (!strcmp(s_apps[i]->id, id)) {
            if (s_apps[i]->dir) native_open(s_apps[i]->dir, arg);    /* from the card */
            else s_apps[i]->open(arg);
            return true;
        }
    return false;
}

int app_count(void) { return s_n; }
const app_t *app_at(int i) { return i >= 0 && i < s_n ? s_apps[i] : NULL; }

static void sys_open(void *arg) { app_open((const char *)arg, NULL); }

static void restart_answer(int b, void *arg) { (void)arg; if (b == 1) plat_restart(); }
void desk_ask_restart(void)
{
    static const char *const btns[] = { "Cancel", "Restart" };
    wm_alert_kind(WM_CAUTION, "Restart the Tab5?", "Open windows close and unsaved notes are lost.", btns, 2, 1, restart_answer, NULL);
}

/* ---- power: the display sleeps after a while untouched (setting "sleep_min", 0 = never), any tap
 * or key wakes it (and that first tap does nothing else); Shut Down cuts the power ---------------- */
static const char *const OK1[] = { "OK" };
static lv_obj_t *s_sleep_blocker;
bool desk_asleep(void) { return s_sleep_blocker != NULL; }
void desk_wake(void)
{
    if (!s_sleep_blocker) return;
    lv_obj_delete(s_sleep_blocker);
    s_sleep_blocker = NULL;
    plat_display_sleep(false);
    lv_display_trigger_activity(NULL);
}
static void wake_tap(lv_event_t *e) { (void)e; desk_wake(); }
void desk_sleep(void)
{
    if (s_sleep_blocker) return;
    wm_menu_close();
    s_sleep_blocker = lv_obj_create(lv_layer_sys());          /* over everything: swallows the waking tap */
    lv_obj_remove_style_all(s_sleep_blocker);
    lv_obj_set_size(s_sleep_blocker, LV_PCT(100), LV_PCT(100));
    lv_obj_add_flag(s_sleep_blocker, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_sleep_blocker, wake_tap, LV_EVENT_PRESSED, NULL);
    plat_display_sleep(true);
}
static bool busy_now(void)                                     /* things that need the screen on */
{
    uint32_t p;
    return plat_srec_status(NULL, NULL, NULL) || plat_camera_recording() || plat_media_state(&p) == PM_PLAYING;
}
static void power_tick(lv_timer_t *t)
{
    (void)t;
    int mins = plat_setting_get("sleep_min", 5);
    if (!s_sleep_blocker && mins > 0 && lv_display_get_inactive_time(NULL) > (uint32_t)mins * 60000 && !busy_now()) desk_sleep();
    /* low battery: say so once each time it drops to 10% on battery */
    static bool warned;
    plat_battery_t b;
    plat_battery(&b);
    if (b.ready && b.percent >= 0) {
        if (!b.usb && b.percent <= 10 && !warned) {
            warned = true;
            desk_wake();
            char m[120];
            snprintf(m, sizeof m, "%d%% left. Plug the Tab5 into USB soon: at 5%% it turns itself off to protect the battery.", b.percent);
            wm_alert_kind(WM_CAUTION, "The battery is low.", m, OK1, 1, 0, NULL, NULL);
        } else if (b.usb || b.percent > 15) warned = false;
    }
}
static void off_answer(int b, void *arg)
{
    (void)arg;
    if (b != 1) return;
    plat_sound("close");
    /* finish what's being written first, so nothing is left half a file */
    if (rec_active()) rec_stop();
    plat_srec_stop();
    plat_media_close();
    if (plat_camera_recording()) { plat_camera_record(NULL, false, NULL, NULL); plat_sleep_ms(400); }
    if (!plat_power_off())
        wm_alert_kind(WM_NOTE, "The Tab5 is still on.", "It's plugged into USB, which keeps it running. Unplug it and choose Shut Down again, or choose Sleep.", OK1, 1, 0, NULL, NULL);
}
void desk_ask_off(void)
{
    static const char *const btns[] = { "Cancel", "Shut Down" };
    wm_alert_kind(WM_CAUTION, "Shut down the Tab5?", "Open windows close and unsaved notes are lost. Press the power button to turn it back on.", btns, 2, 1, off_answer, NULL);
}

/* System menu, as Mac OS 9's: About; the desk accessories (small apps) by name; then the
 * Applications, Control Panels and Lua Apps submenus. Sleep, Restart and Shut Down are in the
 * desktop's Special menu. */
static int by_name(const void *a, const void *b) { return strcasecmp((*(const app_t *const *)a)->name, (*(const app_t *const *)b)->name); }
static int apps_sorted(unsigned char place, const app_t **out, int max)
{
    int n = 0;
    for (int i = 0; i < s_n && n < max; i++) if (s_apps[i]->place == place) out[n++] = s_apps[i];
    qsort(out, n, sizeof out[0], by_name);
    return n;
}
static wm_item_t s_app_items[48];
static wm_menu_t s_apps_menu;
static void build_system_menu(void)
{
    native_scan();
    const app_t *list[48];
    int na = apps_sorted(APP_APPLICATION, list, 48);
    for (int i = 0; i < na; i++) s_app_items[i] = (wm_item_t){ .label = list[i]->name, .fn = sys_open, .arg = (void *)list[i]->id, .icon = list[i]->icon };
    s_apps_menu = (wm_menu_t){ "Applications", s_app_items, na };
    wm_item_t it[32];
    int n = 0;
    memset(it, 0, sizeof it);
    it[n++] = (wm_item_t){ .label = "About This Computer", .fn = sys_open, .arg = (void *)"about", .icon = "bench" };
    it[n++] = (wm_item_t){ 0 };
    int nd = apps_sorted(APP_ACCESSORY, list, 20);
    for (int i = 0; i < nd; i++) it[n++] = (wm_item_t){ .label = list[i]->name, .fn = sys_open, .arg = (void *)list[i]->id, .icon = list[i]->icon };
    if (nd) it[n++] = (wm_item_t){ 0 };
    it[n++] = (wm_item_t){ .label = "Applications", .icon = "apps", .sub = &s_apps_menu };
    it[n++] = (wm_item_t){ .label = "Control Panels", .icon = "panels", .sub = &PANELS_MENU };
    it[n++] = (wm_item_t){ .label = "Lua Apps", .icon = "lua", .sub = lua_apps_menu() };
    wm_set_system_menu(it, n);
}

/* The Applications window: a folder of the applications' icons. As on the desktop, a tap selects
 * one (dark icon, inverted name), a double tap opens it, and a long press offers Open and Add to (or
 * Remove from) Desktop. */
static wm_win_t *s_launcher;
static struct { lv_obj_t *tile[24]; const char *id[24]; int n, sel, tap; uint32_t tap_ms; } L;
static void launcher_closed(wm_win_t *w) { (void)w; s_launcher = NULL; L.n = 0; }
static void launcher_select(int i)
{
    L.sel = i;
    for (int k = 0; k < L.n; k++) {
        bool sel = k == i;
        lv_obj_t *lab = lv_obj_get_child(L.tile[k], 1);
        lv_obj_set_style_bg_opa(lab, sel ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(lab, lv_color_hex(sel ? C_HI : C_INK), 0);
        lv_obj_set_style_image_recolor_opa(lv_obj_get_child(L.tile[k], 0), sel ? LV_OPA_40 : LV_OPA_TRANSP, 0);
    }
}
static void tile_open(void *arg) { app_open((const char *)arg, NULL); }
static void tile_add(void *arg) { wm_desktop_add_app((const char *)arg); }
static void tile_remove(void *arg) { wm_desktop_remove_app((const char *)arg); }
static void launch_tile(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) { launcher_select(i); return; }
    if (c == LV_EVENT_LONG_PRESSED) {
        L.tap = -1;
        lv_point_t p;
        lv_indev_get_point(lv_indev_active(), &p);
        bool on = wm_desktop_has_app(L.id[i]);
        wm_item_t it[] = { { .label = "Open", .fn = tile_open, .arg = (void *)L.id[i] }, { 0 },
                           { .label = on ? "Remove from Desktop" : "Add to Desktop", .fn = on ? tile_remove : tile_add, .arg = (void *)L.id[i] } };
        wm_context_menu(it, 3, p.x, p.y);
        return;
    }
    if (c != LV_EVENT_SHORT_CLICKED) return;
    if (L.tap == i && lv_tick_elaps(L.tap_ms) < 450) {
        L.tap = -1;
        plat_sound("open");
        app_open(L.id[i], NULL);
    } else { L.tap = i; L.tap_ms = lv_tick_get(); }
}
static void launcher_bg(lv_event_t *e) { if (lv_event_get_target_obj(e) == lv_event_get_current_target_obj(e)) launcher_select(-1); }
static void launcher_key(wm_win_t *w, uint32_t key, uint8_t mods)
{
    (void)w; (void)mods;
    if (!L.n) return;
    if (key == LV_KEY_RIGHT || key == LV_KEY_DOWN) launcher_select(L.sel < 0 ? 0 : (L.sel + 1) % L.n);
    else if (key == LV_KEY_LEFT || key == LV_KEY_UP) launcher_select(L.sel <= 0 ? L.n - 1 : L.sel - 1);
    else if (key == LV_KEY_ENTER && L.sel >= 0) app_open(L.id[L.sel], NULL);
}
static void launcher_open(const char *arg)
{
    (void)arg;
    native_scan();                                          /* a card put in since */
    if (s_launcher) { wm_focus(s_launcher); return; }
    wm_win_cfg_t c = { .title = "Applications", .x = -1, .w = 520, .h = 300, .resizable = true, .app_name = "Desktop",
                       .on_close = launcher_closed, .on_key = launcher_key };
    s_launcher = wm_window(&c);
    const app_t *list[48];
    int na = apps_sorted(APP_APPLICATION, list, 48);
    lv_obj_t *col = lv_obj_create(wm_content(s_launcher));
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, LV_PCT(100), LV_PCT(100));
    ui_flex(col, LV_FLEX_FLOW_COLUMN, 0, 0);
    char b[48];
    snprintf(b, sizeof b, "%d applications", na);
    lv_obj_t *hd = ui_label(col, b, T5F_META, C_INK);
    lv_obj_set_width(hd, LV_PCT(100));
    lv_obj_set_style_text_align(hd, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_ver(hd, PT(3), 0);
    lv_obj_set_style_border_side(hd, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(hd, lv_color_hex(C_SH), 0);
    lv_obj_set_style_border_width(hd, ui_hair(), 0);
    lv_obj_t *sv = ui_scrollview(col, false);
    lv_obj_set_flex_grow(lv_obj_get_parent(sv), 1);
    lv_obj_set_style_bg_color(lv_obj_get_parent(sv), lv_color_hex(C_HI), 0);
    lv_obj_set_style_bg_opa(lv_obj_get_parent(sv), LV_OPA_COVER, 0);
    lv_obj_add_flag(sv, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(sv, launcher_bg, LV_EVENT_PRESSED, NULL);
    ui_flex(sv, LV_FLEX_FLOW_ROW_WRAP, 6, 8);
    L.n = 0; L.sel = L.tap = -1;
    for (int i = 0; i < na; i++) {
        lv_obj_t *t = lv_obj_create(sv);
        lv_obj_remove_style_all(t);
        lv_obj_set_size(t, PT(92), PT(84));                 /* room for a name on two lines */
        ui_flex(t, LV_FLEX_FLOW_COLUMN, 3, 4);
        lv_obj_set_flex_align(t, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(t, LV_OBJ_FLAG_EVENT_BUBBLE);     /* drags still scroll the folder */
        lv_obj_add_event_cb(t, launch_tile, LV_EVENT_ALL, (void *)(intptr_t)i);
        lv_obj_t *ic = wm_icon(t, list[i]->icon, 32);
        lv_obj_remove_flag(ic, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_image_recolor(ic, lv_color_hex(C_INK), 0);
        lv_obj_t *l = ui_label(t, list[i]->name, T5F_META, C_INK);
        lv_obj_set_style_max_width(l, LV_PCT(100), 0);
        lv_text_attributes_t at = { 0 };
        if (lv_text_get_width(list[i]->name, (uint32_t)strlen(list[i]->name), ui_font(T5F_META), &at) > PT(92 - 12))
            lv_obj_set_width(l, LV_PCT(100));                 /* too wide for one line: the tile's width, so it wraps to two */
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_bg_color(l, lv_color_hex(C_INK), 0);
        lv_obj_set_style_bg_opa(l, LV_OPA_TRANSP, 0);
        lv_obj_set_style_pad_hor(l, PT(2), 0);
        L.tile[L.n] = t;
        L.id[L.n++] = list[i]->id;
    }
}
static const app_t LAUNCHER = { "launcher", "Applications", "apps", launcher_open, APP_HIDDEN };

/* A document in the app that opens its kind (Files and the Open dialogs use it). */
static bool ext(const char *path, const char *e)
{
    const char *d = strrchr(path, '.');
    return d && !strcasecmp(d + 1, e);
}
bool app_open_document(const char *path)
{
    if (ext(path, "dash")) {
        const char *b = strrchr(path, '/');
        b = b ? b + 1 : path;
        char n[64];
        snprintf(n, sizeof n, "%.*s", (int)(strlen(b) - 5), b);
        return app_open("dashboards", n);
    }
    if (ext(path, "lua") && app_open("editor", path)) return true;
    if (ext(path, "txt") || ext(path, "csv") || ext(path, "md") || ext(path, "lua") || ext(path, "log")) return app_open("notes", path);
    if (ext(path, "wav") || ext(path, "mp3") || ext(path, "avi")) return app_open("player", path);
    if (ext(path, "jpg") || ext(path, "jpeg") || ext(path, "png") || ext(path, "bmp")) return app_open("picture", path);   /* the picture viewer */
    return false;
}

/* Desktop icons: volumes and Trash, each with a contextual menu on long-press. */
static void vol_open(void *arg) { app_open("files", arg); }
static void vol_info(void *arg) { char b[48]; snprintf(b, sizeof b, "info:%s", (const char *)arg); app_open("files", b); }
static void trash_empty(void *arg) { (void)arg; app_open("files", "trash:empty"); }
static void vol_eject(void *arg)
{
    const char *path = arg;
    static const char *const ok[] = { "OK" };
    if (plat_volume_eject(path)) {
        char m[96];
        snprintf(m, sizeof m, "You can remove the %s now.", strcmp(path, "/usb") ? "card" : "drive");
        wm_alert_kind(WM_NOTE, "Ejected.", m, ok, 1, 0, NULL, NULL);
    } else wm_alert_kind(WM_STOP, "It couldn't be ejected.", "A file on it may still be open, for example by the recorder.", ok, 1, 0, NULL, NULL);
}
/* USB disk mode: the card as a drive on the computer at the USB-C port, with a small window that
 * says so until the computer ejects it (or Stop Sharing) */
static struct { wm_win_t *w; lv_timer_t *tick; } DM;
static void dm_closed(wm_win_t *w) { (void)w; if (DM.tick) lv_timer_delete(DM.tick); memset(&DM, 0, sizeof DM); }
static void dm_stop(lv_event_t *e) { (void)e; plat_disk_mode_stop(); }
static void dm_tick(lv_timer_t *t)
{
    (void)t;
    if (plat_disk_mode()) return;
    wm_close(DM.w);                                   /* ejected (or stopped): the card is back */
    plat_sound("drop");
}
static void dm_window(void)
{
    if (DM.w) { wm_focus(DM.w); return; }
    wm_win_cfg_t c = { .title = "USB Disk Mode", .x = -1, .w = 380, .h = 150, .app_name = "Desktop", .on_close = dm_closed };
    DM.w = wm_window(&c);
    lv_obj_t *b = wm_content(DM.w);
    ui_flex(b, LV_FLEX_FLOW_COLUMN, 8, 10);
    lv_obj_t *r = lv_obj_create(b);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(r, LV_FLEX_FLOW_ROW, 10, 0);
    wm_icon(r, "sd", 32);
    lv_obj_t *l = ui_label(r, "The microSD card is a drive on the computer at the USB-C port. Eject it there when you're done; "
                              "Bench OS gets it back then.", T5F_BODY, C_INK);
    lv_obj_set_width(l, PT(290));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *bt = lv_obj_create(b);
    lv_obj_remove_style_all(bt);
    lv_obj_set_size(bt, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(bt, LV_FLEX_FLOW_ROW, 8, 0);
    lv_obj_set_flex_align(bt, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *hint = ui_label(bt, "Eject it on the computer first.", T5F_META, C_INK2);
    lv_obj_set_flex_grow(hint, 1);
    ui_button(bt, "Stop Sharing", false, dm_stop, NULL);
    DM.tick = lv_timer_create(dm_tick, 500, NULL);
    wm_fit_height(DM.w);
}
static void dm_answer(int button, void *arg)
{
    (void)arg;
    if (button != 1) return;
    char err[128];
    if (!plat_disk_mode_start(err, sizeof err)) {
        static const char *const ok[] = { "OK" };
        wm_alert_kind(WM_STOP, "The card couldn't be shared.", err, ok, 1, 0, NULL, NULL);
        return;
    }
    dm_window();
}
static void vol_share(void *arg)
{
    (void)arg;
    static const char *const btns[] = { "Cancel", "Share" };
    wm_alert_kind(WM_NOTE, "Share the microSD card over USB-C?",
                  "It shows up as a drive on the computer connected to the USB-C port, and Bench OS can't use it until "
                  "the computer ejects it.", btns, 2, 1, dm_answer, NULL);
}
static void vol_context(void *arg, int x, int y)
{
    const plat_volume_t *v;
    int nv = plat_volumes_all(&v);
    bool removable = false;
    for (int i = 0; i < nv; i++) if (!strcmp(v[i].path, arg)) removable = v[i].removable;
    bool sd = !strcmp(arg, "/sd");
    wm_item_t it[] = { { .label = "Open", .fn = vol_open, .arg = arg }, { .label = "Get Info...", .fn = vol_info, .arg = arg },
                       { 0 }, { .label = "Eject", .fn = vol_eject, .arg = arg }, { .label = "Share over USB-C...", .fn = vol_share, .arg = arg } };
    wm_context_menu(it, removable ? (sd ? 5 : 4) : 2, x, y);
}
/* removable volumes: their icons follow what's plugged in */
static void vol_poll(lv_timer_t *t)
{
    (void)t;
    const plat_volume_t *v;
    int nv = plat_volumes_all(&v);
    for (int i = 0; i < nv; i++) if (v[i].removable) wm_desktop_icon_show(v[i].label, plat_volume_present(v[i].path));
    if (plat_disk_mode() && !DM.w) dm_window();          /* however it started, there's a way to stop it */
}
static void trash_context(void *arg, int x, int y)
{
    (void)arg;
    wm_item_t it[] = { { .label = "Open", .fn = vol_open, .arg = (void *)"trash:" }, { 0 }, { .label = "Empty Trash...", .fn = trash_empty } };
    wm_context_menu(it, 3, x, y);
}

static void open_start(lv_timer_t *t) { (void)t; app_open("dashboards", NULL); }
static void autostart_cb(lv_timer_t *t) { (void)t; sensorfile_start(); lrt_autostart(); }   /* your own sensors: files and Lua apps */

static void startup_show(void);
/* Optional apps from bench-os-apps (their own licences, their own repository): a build that
 * includes them overrides this to register them. */
__attribute__((weak)) void bench_apps_register(void) {}
void desk_start(void)
{
    app_about_register();
    app_register(&LAUNCHER);
    app_panels_register();
    app_notes_register();
    app_dashboards_register();
    app_files_register();
    app_recorder_register();
    app_camera_register();
    app_mesh_register();
    app_media_register();
    app_suite_register();
    app_luatools_register();
    bench_apps_register();
    tsdb_set_fahrenheit(plat_setting_get("temp_f", 0));     /* before anything shows a temperature */
    alerts_init();
    static bool icons_done;
    if (!icons_done) {
        icons_done = true;
        const plat_volume_t *v;
        int nv = plat_volumes_all(&v);
        for (int i = 0; i < nv; i++) wm_desktop_icon_ex(v[i].label, v[i].icon, vol_open, (void *)v[i].path, vol_context);
        /* Applications and Dashboards are app icons the desktop adds itself (wm.c) */
        wm_desktop_icon_ex("Trash", "trash", vol_open, (void *)"trash:", trash_context);
        lv_timer_create(vol_poll, 2000, NULL);
        vol_poll(NULL);
        mesh_start();                 /* waits for a Meshtastic node on the USB-A port */
        lv_timer_create(power_tick, 1000, NULL);
    }
    lrt_install_samples();
    static bool autostarted;
    if (!autostarted) { autostarted = true; lv_timer_t *at = lv_timer_create(autostart_cb, 3000, NULL); lv_timer_set_repeat_count(at, 1); }   /* once sensors are up */
    build_system_menu();
    wm_init();
    wm_set_wallpaper(plat_setting_get("wall", 0));
    /* the bench dashboard opens once the sensor service has had a moment to find sensors */
    lv_timer_t *t = lv_timer_create(open_start, 1500, NULL);
    lv_timer_set_repeat_count(t, 1);
    if (plat_setting_get("startup", 1)) startup_show();
}

/* ---- the startup screen: a welcome box with a progress bar over a plain desktop, and a row of
 * icons along the bottom for what was found, one at a time. A tap skips it. ------------------------ */
static struct { lv_obj_t *scr, *bar, *row; lv_timer_t *t; int step, n; const char *icons[12]; } SU;
static void startup_done(void)
{
    if (SU.t) lv_timer_delete(SU.t);
    if (SU.scr) lv_obj_delete(SU.scr);
    memset(&SU, 0, sizeof SU);
}
static void startup_tap(lv_event_t *e) { (void)e; startup_done(); }
static void startup_tick(lv_timer_t *t)
{
    (void)t;
    if (SU.step < SU.n) {
        lv_obj_t *ic = wm_icon(SU.row, SU.icons[SU.step], 32);
        lv_obj_remove_flag(ic, LV_OBJ_FLAG_CLICKABLE);
    }
    SU.step++;
    ui_progress_set(SU.bar, SU.step * 100 / (SU.n + 2));
    if (SU.step >= SU.n + 2) startup_done();
}
static void startup_show(void)
{
    plat_battery_t b;
    plat_battery(&b);
    int n = 0;
    SU.icons[n++] = "chip";
    SU.icons[n++] = "internal";
    if (plat_volume_present("/sd")) SU.icons[n++] = "sd";
    if (plat_volume_present("/usb")) SU.icons[n++] = "usb";
    SU.icons[n++] = "speaker";
    SU.icons[n++] = "bright";
    SU.icons[n++] = "camera";
    if (plat_usbser_present()) SU.icons[n++] = "mesh";
    if (b.ready) SU.icons[n++] = "lock";
    SU.icons[n++] = "lua";
    SU.icons[n++] = "panels";
    SU.n = n;
    SU.scr = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(SU.scr);
    lv_obj_set_size(SU.scr, LV_PCT(100), LV_PCT(100));
    static const uint32_t WALL[] = { 0x34428e, 0x5d64b8, 0x55575e, 0x3d6f73 };     /* wm_set_wallpaper's colors */
    lv_obj_set_style_bg_color(SU.scr, lv_color_hex(WALL[LV_CLAMP(0, plat_setting_get("wall", 0), 3)]), 0);
    lv_obj_set_style_bg_opa(SU.scr, LV_OPA_COVER, 0);
    lv_obj_add_flag(SU.scr, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(SU.scr, startup_tap, LV_EVENT_CLICKED, NULL);
    lv_obj_t *box = lv_obj_create(SU.scr);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, PT(300), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(box, lv_color_hex(0xe4e4e4), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(box, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(box, ui_line(), 0);
    lv_obj_set_style_shadow_width(box, PT(8), 0);
    lv_obj_set_style_shadow_offset_y(box, PT(3), 0);
    lv_obj_set_style_shadow_opa(box, LV_OPA_40, 0);
    ui_bevel(box, false);
    ui_flex(box, LV_FLEX_FLOW_COLUMN, 8, 16);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(box);
    wm_icon(box, "bench", 64);
    ui_label(box, "Welcome to Bench OS", T5F_HERO, C_INK);
    ui_label(box, "version " BENCH_VERSION, T5F_META, C_INK2);
    SU.bar = ui_progress(box, 220);
    SU.row = lv_obj_create(SU.scr);
    lv_obj_remove_style_all(SU.row);
    lv_obj_set_size(SU.row, LV_PCT(100), PT(44));
    lv_obj_align(SU.row, LV_ALIGN_BOTTOM_LEFT, PT(8), 0);
    ui_flex(SU.row, LV_FLEX_FLOW_ROW, 6, 0);
    lv_obj_set_flex_align(SU.row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(SU.row, LV_OBJ_FLAG_CLICKABLE);
    SU.t = lv_timer_create(startup_tick, 170, NULL);
}

static void restart_async(void *p)
{
    (void)p;
    wm_rebuild();
    wm_set_wallpaper(plat_setting_get("wall", 0));
    app_open("panels", "display");
}

void desk_restart(void) { plat_ui_async(restart_async, NULL); }
