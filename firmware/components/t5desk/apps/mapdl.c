// Download Maps (from the Mesh app's Map menu): fetches the USGS Topo map onto the microSD card
// over Wi-Fi, for the whole United States at overview detail or around the map's center in more
// detail, with an estimate first, progress, and Stop. Tiles already on the card are skipped, so a
// stopped download can be started again.
#include <stdio.h>
#include <string.h>
#include "t5desk/app.h"
#include "t5desk/maptile.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

static const char *const WHERE[] = { "The United States", "Around the map's center" };
static const char *const US_DETAIL[] = { "Overview (zoom 8)", "More detail (zoom 9)", "Most detail (zoom 10)" };
static const char *const RADIUS[] = { "10 km", "25 km", "50 km", "100 km", "200 km" };
static const int RADIUS_KM[] = { 10, 25, 50, 100, 200 };
static const char *const DETAIL[] = { "Zoom 12", "Zoom 13", "Zoom 14 (streets)", "Zoom 15", "Zoom 16 (most)" };

static struct {
    wm_win_t *w;
    lv_obj_t *where, *us, *radius, *detail, *around_row, *us_row, *est, *bar, *status, *go;
    lv_timer_t *tick;
    double lat, lon;
    bool have_centre;
    map_area_t areas[4];
    int nareas;
    uint32_t tiles;
} D;

static int areas(map_area_t *out)
{
    if (ui_radios_get(D.where) == 0) {
        int zmax = 8 + ui_popup_get(D.us);
        out[0] = (map_area_t){ 49.5, -125.0, 24.4, -66.9, 3, zmax };            /* the lower 48 */
        out[1] = (map_area_t){ 71.5, -170.0, 51.2, -129.9, 3, zmax < 7 ? zmax : 7 };   /* Alaska, less deep */
        out[2] = (map_area_t){ 22.3, -160.3, 18.9, -154.8, 3, zmax };           /* Hawai'i */
        return 3;
    }
    int zmax = 12 + ui_popup_get(D.detail);
    out[0] = map_area_around(D.lat, D.lon, RADIUS_KM[ui_popup_get(D.radius)], 8, zmax);
    return 1;
}
static void btn_text(const char *t)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(D.go); i++) {
        lv_obj_t *c = lv_obj_get_child(D.go, (int32_t)i);
        if (lv_obj_check_type(c, &lv_label_class)) { lv_label_set_text(c, t); return; }
    }
}
static void estimate(void)
{
    bool us = ui_radios_get(D.where) == 0;
    if (us) lv_obj_remove_flag(D.us_row, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(D.us_row, LV_OBJ_FLAG_HIDDEN);
    if (!us) lv_obj_remove_flag(D.around_row, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(D.around_row, LV_OBJ_FLAG_HIDDEN);
    D.nareas = areas(D.areas);
    D.tiles = 0;
    for (int i = 0; i < D.nareas; i++) D.tiles += map_area_tiles(&D.areas[i]);
    char b[160];
    uint32_t mb = D.tiles * MAPS_TILE_KB / 1024 + 1, min = D.tiles * 55 / 100 / 60 + 1;
    if (!us && !D.have_centre) snprintf(b, sizeof b, "The map has no center yet: open the Map tab and move it where you want first.");
    else if (D.tiles > MAPS_MAX_TILES) snprintf(b, sizeof b, "%lu tiles: too many at once. Choose a smaller area or less detail.", (unsigned long)D.tiles);
    else snprintf(b, sizeof b, "About %lu tiles, %lu MB on the card, %lu minute%s (fewer if some are already there).",
                  (unsigned long)D.tiles, (unsigned long)mb, (unsigned long)min, min == 1 ? "" : "s");
    lv_label_set_text(D.est, b);
    if (D.tiles > MAPS_MAX_TILES || (!us && !D.have_centre)) lv_obj_add_state(D.go, LV_STATE_DISABLED);
    else lv_obj_remove_state(D.go, LV_STATE_DISABLED);
}
static void on_change(lv_event_t *e) { (void)e; plat_map_status_t s; plat_maps_status(&s); if (!s.running) estimate(); }
static void show_status(void)
{
    plat_map_status_t s;
    plat_maps_status(&s);
    char b[160];
    if (s.running || s.finished) {
        ui_progress_set(D.bar, s.total ? (int)((uint64_t)s.done * 100 / s.total) : 0);
        double mb = s.bytes / 1048576.0;
        if (s.running) snprintf(b, sizeof b, "%lu of %lu tiles (%.1f MB)%s%s", (unsigned long)s.done, (unsigned long)s.total, mb,
                                s.error[0] ? ". Last problem: " : "", s.error);
        else snprintf(b, sizeof b, "%s %lu new tiles (%.1f MB); %lu were on the card already, %lu have no map%s%s", s.canceled ? "Stopped." : "Done.",
                      (unsigned long)s.fetched, mb, (unsigned long)s.skipped, (unsigned long)s.blank, s.failed ? ". Failed: " : "", s.failed ? s.error : "");
        lv_label_set_text(D.status, b);
    }
    btn_text(s.running ? "Stop" : "Download");
    if (s.running) lv_obj_remove_state(D.go, LV_STATE_DISABLED);
}
static void watch(lv_timer_t *t);
static void on_go(lv_event_t *e)
{
    (void)e;
    plat_map_status_t s;
    plat_maps_status(&s);
    if (s.running) { plat_maps_cancel(); return; }
    char err[96];
    if (!plat_maps_download(D.areas, D.nareas, err, sizeof err)) {
        static const char *const ok[] = { "OK" };
        wm_alert_kind(WM_STOP, "The maps couldn't be downloaded.", err, ok, 1, 0, NULL, NULL);
        return;
    }
    plat_sound("press");
    lv_timer_create(watch, 1000, NULL);
    show_status();
}
/* the end of a download, said out loud whether or not the window is still open: a watcher of its
 * own, started with the download */
static void watch(lv_timer_t *t)
{
    plat_map_status_t s;
    plat_maps_status(&s);
    if (s.running) return;
    lv_timer_delete(t);
    if (!s.finished) return;
    char b[200];
    snprintf(b, sizeof b, "%lu new tiles (%.1f MB). %lu were on the card already and %lu have no map (outside the US, or open water).%s%s",
             (unsigned long)s.fetched, s.bytes / 1048576.0, (unsigned long)s.skipped, (unsigned long)s.blank,
             s.failed ? " Some failed: " : "", s.failed ? s.error : "");
    static const char *const ok[] = { "OK" };
    bool bad = s.failed && !s.fetched;
    wm_alert_kind(bad ? WM_STOP : WM_NOTE, s.canceled ? "The map download stopped." : "The maps are on the card.", b, ok, 1, 0, NULL, NULL);
    plat_sound(bad ? "alert" : "message");
}
static void on_tick(lv_timer_t *t) { (void)t; if (wm_showing(D.w)) show_status(); }
static void closed(wm_win_t *w) { (void)w; if (D.tick) lv_timer_delete(D.tick); memset(&D, 0, sizeof D); }
static lv_obj_t *row(lv_obj_t *parent)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(r, LV_FLEX_FLOW_ROW, 8, 0);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return r;
}

void mapdl_open(double lat, double lon, bool have_centre)
{
    if (D.w) { D.lat = lat; D.lon = lon; D.have_centre = have_centre; estimate(); wm_focus(D.w); return; }
    D.lat = lat; D.lon = lon; D.have_centre = have_centre;
    wm_win_cfg_t c = { .title = "Download Maps", .x = -1, .w = 440, .h = 260, .app_name = "Mesh", .on_close = closed };
    D.w = wm_window(&c);
    lv_obj_t *b = wm_content(D.w);
    ui_flex(b, LV_FLEX_FLOW_COLUMN, 6, 10);
    lv_obj_t *g = ui_group(b, "Download the topographic map for", false);
    D.where = ui_radios(g, WHERE, 2, have_centre ? 1 : 0, true, on_change, NULL);
    wm_item_t it[5];
    D.us_row = row(g);
    for (int i = 0; i < 3; i++) it[i] = (wm_item_t){ .label = US_DETAIL[i] };
    ui_label(D.us_row, "Detail:", T5F_BODY, C_INK);
    D.us = ui_popup(D.us_row, it, 3, 0, 180, on_change, NULL);
    D.around_row = row(g);
    for (int i = 0; i < 5; i++) it[i] = (wm_item_t){ .label = RADIUS[i] };
    ui_label(D.around_row, "Within", T5F_BODY, C_INK);
    D.radius = ui_popup(D.around_row, it, 5, 1, 80, on_change, NULL);
    for (int i = 0; i < 5; i++) it[i] = (wm_item_t){ .label = DETAIL[i] };
    ui_label(D.around_row, "to", T5F_BODY, C_INK);
    D.detail = ui_popup(D.around_row, it, 5, 2, 150, on_change, NULL);
    D.est = ui_label(b, "", T5F_BODY, C_INK);
    lv_obj_set_width(D.est, LV_PCT(100));
    lv_label_set_long_mode(D.est, LV_LABEL_LONG_MODE_WRAP);
    D.bar = ui_progress(b, 300);
    lv_obj_set_width(D.bar, LV_PCT(100));
    D.status = ui_label(b, "Tiles already on the card are skipped, so a stopped download can carry on later.", T5F_META, C_INK2);
    lv_obj_set_width(D.status, LV_PCT(100));
    lv_label_set_long_mode(D.status, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *r = row(b);
    lv_obj_t *cr = ui_label(r, MAPS_CREDIT " (public domain)", T5F_META, C_INK2);
    lv_obj_set_width(cr, PT(290));
    lv_label_set_long_mode(cr, LV_LABEL_LONG_MODE_WRAP);
    D.go = ui_button(r, "Download", true, on_go, NULL);
    estimate();
    show_status();
    D.tick = lv_timer_create(on_tick, 500, NULL);
    wm_fit_height(D.w);
}
