// Find File: names containing some text, on one volume or all of them. The search walks folders
// a few at a time from a timer, so the desktop keeps moving; results arrive as it goes. Tap a
// result to show it in its folder.
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "t5desk/app.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

#define MAXR 150
#define MAXQ 256
static PSRAM_BSS struct {
    wm_win_t *w;
    lv_obj_t *field, *where, *list, *status, *find_btn;
    char want[64];
    char queue[MAXQ][160];            /* folders still to look in */
    int qh, qt;
    int found, looked;
    lv_timer_t *walk;
    const plat_volume_t *vols;
    int nvols;
} FF;

static bool contains(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    for (const char *p = hay; *p; p++) if (!strncasecmp(p, needle, n)) return true;
    return !n;
}
static void push(const char *dir) { if ((FF.qt + 1) % MAXQ != FF.qh) { snprintf(FF.queue[FF.qt], sizeof FF.queue[0], "%s", dir); FF.qt = (FF.qt + 1) % MAXQ; } }
static void reveal(lv_event_t *e)
{
    const char *path = lv_obj_get_user_data(lv_event_get_current_target_obj(e));
    char dir[160];
    snprintf(dir, sizeof dir, "%s", path);
    char *sl = strrchr(dir, '/');
    if (sl && sl != dir) *sl = 0;
    app_open("files", dir);
}
static void free_path(lv_event_t *e) { lv_free(lv_obj_get_user_data(lv_event_get_current_target_obj(e))); }
static void add_result(const char *path, bool dir)
{
    lv_obj_t *r = lv_obj_create(FF.list);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(r, LV_FLEX_FLOW_ROW, 6, 0);
    lv_obj_set_style_pad_ver(r, PT(2), 0);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_bg_color(r, lv_color_hex(0xccccff), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    size_t n = strlen(path) + 1;
    char *keep = lv_malloc(n);
    memcpy(keep, path, n);
    lv_obj_set_user_data(r, keep);
    lv_obj_add_event_cb(r, reveal, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(r, free_path, LV_EVENT_DELETE, NULL);
    lv_obj_t *ic = wm_icon(r, dir ? "folder" : "doc", 16);
    lv_obj_remove_flag(ic, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *c = lv_obj_create(r);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, 1, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(c, 1);
    ui_flex(c, LV_FLEX_FLOW_COLUMN, 0, 0);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_CLICKABLE);
    const char *name = strrchr(path, '/');
    lv_obj_t *nl = ui_label(c, name ? name + 1 : path, T5F_BODY, C_INK);
    lv_label_set_long_mode(nl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(nl, LV_PCT(100));
    char where[160];
    snprintf(where, sizeof where, "%.*s", name ? (int)(name - path) : 0, path);
    lv_obj_t *wl = ui_label(c, where[0] ? where : "/", T5F_META, C_INK2);
    lv_label_set_long_mode(wl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(wl, LV_PCT(100));
}
static void set_status(void)
{
    char b[96];
    bool going = FF.walk && FF.qh != FF.qt;
    if (going) snprintf(b, sizeof b, "Looking... %d found in %d folders", FF.found, FF.looked);
    else snprintf(b, sizeof b, "%d item%s found%s", FF.found, FF.found == 1 ? "" : "s", FF.found >= MAXR ? " (the first 150)" : "");
    lv_label_set_text(FF.status, b);
    lv_label_set_text(lv_obj_get_child(FF.find_btn, 0), going ? "Stop" : "Find");
}
static void stop(void) { if (FF.walk) { lv_timer_delete(FF.walk); FF.walk = NULL; } FF.qh = FF.qt = 0; set_status(); }
static void walk_tick(lv_timer_t *t)
{
    (void)t;
    uint32_t t0 = plat_ms();
    while (FF.qh != FF.qt && plat_ms() - t0 < 25 && FF.found < MAXR) {     /* ~25 ms of looking per tick */
        char dir[160];
        snprintf(dir, sizeof dir, "%s", FF.queue[FF.qh]);
        FF.qh = (FF.qh + 1) % MAXQ;
        char real[220];
        plat_path(dir, real, sizeof real);
        DIR *d = opendir(real);
        if (!d) continue;
        FF.looked++;
        struct dirent *de;
        while ((de = readdir(d)) && FF.found < MAXR) {
            if (de->d_name[0] == '.') continue;
            char p[160], rp[240];
            snprintf(p, sizeof p, "%s/%s", strcmp(dir, "/") ? dir : "", de->d_name);
            snprintf(rp, sizeof rp, "%s/%s", real, de->d_name);
            struct stat st;
            bool isdir = stat(rp, &st) == 0 && S_ISDIR(st.st_mode);
            if (contains(de->d_name, FF.want)) { add_result(p, isdir); FF.found++; }
            if (isdir && strcasecmp(de->d_name, "System Volume Information")) push(p);
        }
        closedir(d);
    }
    if (FF.qh == FF.qt || FF.found >= MAXR) { lv_timer_delete(FF.walk); FF.walk = NULL; plat_sound(FF.found ? "click" : "alert"); }
    set_status();
}
static void start(void)
{
    if (FF.walk) { stop(); return; }
    snprintf(FF.want, sizeof FF.want, "%s", lv_textarea_get_text(FF.field));
    if (!FF.want[0]) { plat_sound("alert"); return; }
    lv_obj_clean(FF.list);
    FF.found = FF.looked = 0;
    FF.qh = FF.qt = 0;
    int where = ui_popup_get(FF.where);
    for (int i = 0; i < FF.nvols; i++) if (where == 0 || where == i + 1) if (plat_volume_present(FF.vols[i].path)) push(FF.vols[i].path);
    FF.walk = lv_timer_create(walk_tick, 30, NULL);
    set_status();
}
static void on_find(lv_event_t *e) { (void)e; start(); }
static void on_ready(lv_event_t *e) { (void)e; if (FF.walk) stop(); start(); }
static void focused(wm_win_t *w) { (void)w; lv_group_t *g = lv_group_get_default(); if (g) lv_group_focus_obj(FF.field); }
static void closed(wm_win_t *w) { (void)w; if (FF.walk) lv_timer_delete(FF.walk); memset(&FF, 0, sizeof FF); }
static void find_open(const char *arg)
{
    (void)arg;
    if (FF.w) { wm_focus(FF.w); return; }
    wm_win_cfg_t c = { .title = "Find File", .x = -1, .w = 440, .h = 340, .resizable = true, .app_name = "Find File", .on_close = closed, .on_focus = focused };
    FF.w = wm_window(&c);
    lv_obj_t *col = lv_obj_create(wm_content(FF.w));
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, LV_PCT(100), LV_PCT(100));
    ui_flex(col, LV_FLEX_FLOW_COLUMN, 6, 10);
    lv_obj_t *g = ui_group(col, "Find items", false);
    lv_obj_t *slot = ui_labeled(g, "Name contains:", 110);
    FF.field = ui_field(slot, "", 240);
    lv_obj_add_event_cb(FF.field, on_ready, LV_EVENT_READY, NULL);
    lv_group_t *gr = lv_group_get_default();
    if (gr) { lv_group_add_obj(gr, FF.field); lv_group_focus_obj(FF.field); }
    FF.nvols = plat_volumes_all(&FF.vols);
    wm_item_t it[8];
    memset(it, 0, sizeof it);
    it[0].label = "All volumes";
    for (int i = 0; i < FF.nvols && i < 7; i++) { it[i + 1].label = FF.vols[i].label; it[i + 1].icon = FF.vols[i].icon; }
    lv_obj_t *s2 = ui_labeled(g, "On:", 110);
    FF.where = ui_popup(s2, it, LV_MIN(FF.nvols, 7) + 1, 0, 150, NULL, NULL);
    FF.find_btn = ui_button(s2, "Find", true, on_find, NULL);
    lv_obj_set_style_margin_left(FF.find_btn, PT(24), 0);
    FF.status = ui_label(col, "", T5F_META, C_INK2);
    lv_obj_t *box = lv_obj_create(col);
    lv_obj_remove_style_all(box);
    lv_obj_set_width(box, LV_PCT(100));
    lv_obj_set_flex_grow(box, 1);
    lv_obj_set_style_bg_color(box, lv_color_hex(C_HI), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(box, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(box, ui_hair(), 0);
    FF.list = ui_scrollview(box, false);
    ui_flex(FF.list, LV_FLEX_FLOW_COLUMN, 0, 4);
    set_status();
    lv_label_set_text(FF.status, "Type part of a name, then press Find.");
}
static const app_t FIND = { "find", "Find File", "find", find_open, APP_ACCESSORY };
void app_find_register(void) { app_register(&FIND); }
