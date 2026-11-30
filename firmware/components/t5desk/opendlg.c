// The Open dialog, as Mac OS 9's: a pop-up naming the folder (its enclosing folders and the other
// volumes are in it), the folder's list (folders first, then the files the caller can open), and
// Cancel and Open. A tap selects, a double tap (or Open) opens a folder or picks a file; Esc cancels.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

#define MAXE 200
#define MAXUP 12
typedef struct { char name[64]; bool dir; } ent_t;
static PSRAM_BSS struct {
    wm_win_t *w;
    lv_obj_t *col, *where_row, *where, *list, *open_btn, *rows[MAXE];
    char dir[200];
    const char *const *exts;
    ui_open_cb_t cb;
    void *arg;
    ent_t e[MAXE];
    int n, sel, tap;
    uint32_t tap_ms;
    char up[MAXUP + 4][200];               /* the pop-up's places: this folder, the ones above it, the other volumes */
    int nup;
} OD;

static bool wanted(const char *name)
{
    if (!OD.exts) return true;
    const char *d = strrchr(name, '.');
    if (!d) return false;
    for (int i = 0; OD.exts[i]; i++) if (!strcasecmp(d + 1, OD.exts[i])) return true;
    return false;
}
static int by_kind_name(const void *a, const void *b)
{
    const ent_t *x = a, *y = b;
    if (x->dir != y->dir) return x->dir ? -1 : 1;
    return strcasecmp(x->name, y->name);
}
static const char *icon_for(const ent_t *e)
{
    if (e->dir) return "folder";
    const char *d = strrchr(e->name, '.');
    if (d && (!strcasecmp(d, ".jpg") || !strcasecmp(d, ".jpeg") || !strcasecmp(d, ".png") || !strcasecmp(d, ".bmp") || !strcasecmp(d, ".gif"))) return "picture";
    if (d && (!strcasecmp(d, ".wav") || !strcasecmp(d, ".mp3") || !strcasecmp(d, ".avi"))) return "media";
    if (d && !strcasecmp(d, ".lua")) return "lua";
    return "doc";
}
static void select_row(int i)
{
    for (int k = 0; k < OD.n; k++) {
        bool s = k == i;
        lv_obj_set_style_bg_opa(OD.rows[k], s ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(OD.rows[k], 1), lv_color_hex(s ? C_HI : C_INK), 0);
        lv_obj_set_style_image_recolor_opa(lv_obj_get_child(OD.rows[k], 0), s ? LV_OPA_40 : LV_OPA_TRANSP, 0);
    }
    OD.sel = i;
    if (i >= 0) { lv_obj_remove_state(OD.open_btn, LV_STATE_DISABLED); lv_obj_scroll_to_view(OD.rows[i], LV_ANIM_OFF); }
    else lv_obj_add_state(OD.open_btn, LV_STATE_DISABLED);
}
static void go(const char *dir);
static void choose(int i)
{
    if (i < 0 || i >= OD.n) return;
    char p[264];
    snprintf(p, sizeof p, "%s/%s", OD.dir, OD.e[i].name);
    if (OD.e[i].dir) { go(p); return; }
    ui_open_cb_t cb = OD.cb;
    void *arg = OD.arg;
    wm_close(OD.w);                        /* closed() clears OD: the callback was copied */
    plat_sound("open");
    if (cb) cb(p, arg);
}
static void on_row(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) { select_row(i); return; }
    if (c != LV_EVENT_SHORT_CLICKED) return;
    if (OD.tap == i && lv_tick_elaps(OD.tap_ms) < 450) { OD.tap = -1; choose(i); }
    else { OD.tap = i; OD.tap_ms = lv_tick_get(); }
}
static void on_where(lv_event_t *e)
{
    int i = ui_popup_get(lv_event_get_current_target_obj(e));
    if (i > 0 && i < OD.nup && OD.up[i][0]) { char d[200]; snprintf(d, sizeof d, "%s", OD.up[i]); go(d); }
}
static void where_build(void)
{
    if (OD.where) lv_obj_delete_async(OD.where);         /* it may be in its own event (on_where) */
    const plat_volume_t *v;
    int nv = plat_volumes(&v);
    static char labels[MAXUP + 4][64];
    wm_item_t it[MAXUP + 4];
    OD.nup = 0;
    /* this folder, then each one above it to its volume */
    char p[200];
    snprintf(p, sizeof p, "%s", OD.dir);
    while (OD.nup < MAXUP) {
        snprintf(OD.up[OD.nup], sizeof OD.up[0], "%s", p);
        const char *label = strrchr(p, '/');
        label = label && label[1] ? label + 1 : p;
        for (int k = 0; k < nv; k++) if (!strcmp(v[k].path, p)) label = v[k].label;
        snprintf(labels[OD.nup], sizeof labels[0], "%s", label);
        it[OD.nup] = (wm_item_t){ .label = labels[OD.nup], .icon = "folder" };
        for (int k = 0; k < nv; k++) if (!strcmp(v[k].path, p)) it[OD.nup].icon = v[k].icon;
        OD.nup++;
        char *s = strrchr(p, '/');
        bool root = false;
        for (int k = 0; k < nv; k++) if (!strcmp(v[k].path, p)) root = true;
        if (root || !s || s == p) break;
        *s = 0;
    }
    /* the other volumes */
    char top[200];
    snprintf(top, sizeof top, "%s", OD.up[OD.nup - 1]);
    bool sep = false;
    for (int k = 0; k < nv && OD.nup < MAXUP + 4; k++) {
        if (!strcmp(v[k].path, top)) continue;
        if (!sep) { it[OD.nup] = (wm_item_t){ 0 }; OD.up[OD.nup][0] = 0; OD.nup++; sep = true; }
        snprintf(OD.up[OD.nup], sizeof OD.up[0], "%s", v[k].path);
        snprintf(labels[OD.nup], sizeof labels[0], "%s", v[k].label);
        it[OD.nup] = (wm_item_t){ .label = labels[OD.nup], .icon = v[k].icon };
        OD.nup++;
    }
    OD.where = ui_popup(OD.where_row, it, OD.nup, 0, 220, on_where, NULL);
}
static void go(const char *dir)
{
    snprintf(OD.dir, sizeof OD.dir, "%s", dir);
    OD.n = 0;
    char real[220];
    plat_path(dir, real, sizeof real);
    DIR *d = opendir(real);
    struct dirent *de;
    while (d && (de = readdir(d)) && OD.n < MAXE) {
        if (de->d_name[0] == '.') continue;
        char full[480];
        snprintf(full, sizeof full, "%s/%s", real, de->d_name);
        struct stat st;
        bool isdir = stat(full, &st) == 0 && S_ISDIR(st.st_mode);
        if (!isdir && !wanted(de->d_name)) continue;
        if (isdir && !strcmp(de->d_name, "System Volume Information")) continue;
        snprintf(OD.e[OD.n].name, sizeof OD.e[0].name, "%s", de->d_name);
        OD.e[OD.n++].dir = isdir;
    }
    if (d) closedir(d);
    qsort(OD.e, OD.n, sizeof OD.e[0], by_kind_name);
    lv_obj_clean(OD.list);
    for (int i = 0; i < OD.n; i++) {
        lv_obj_t *r = lv_obj_create(OD.list);
        lv_obj_remove_style_all(r);
        lv_obj_set_size(r, LV_PCT(100), PT(22));
        ui_flex(r, LV_FLEX_FLOW_ROW, 6, 0);
        lv_obj_set_style_pad_hor(r, PT(4), 0);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_bg_color(r, lv_color_hex(C_INK), 0);
        lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, 0);
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(r, LV_OBJ_FLAG_EVENT_BUBBLE);      /* drags scroll the list */
        lv_obj_add_event_cb(r, on_row, LV_EVENT_ALL, (void *)(intptr_t)i);
        lv_obj_t *ic = wm_icon(r, icon_for(&OD.e[i]), 16);
        lv_obj_remove_flag(ic, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_image_recolor(ic, lv_color_hex(C_INK), 0);
        lv_obj_t *l = ui_label(r, OD.e[i].name, T5F_BODY, C_INK);
        lv_obj_set_flex_grow(l, 1);
        lv_obj_set_width(l, 1);
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
        OD.rows[i] = r;
    }
    if (!OD.n) ui_label(OD.list, d ? "Nothing here to open." : "This folder can't be read.", T5F_META, C_INK2);
    OD.tap = -1;
    select_row(-1);
    where_build();
}
static void on_open(lv_event_t *e) { (void)e; if (OD.sel >= 0) choose(OD.sel); }
static void on_cancel(lv_event_t *e) { (void)e; wm_close(OD.w); }
static void on_key(wm_win_t *w, uint32_t k, uint8_t mods)
{
    (void)w; (void)mods;
    if (k == LV_KEY_DOWN && OD.n) select_row(OD.sel < 0 ? 0 : LV_MIN(OD.sel + 1, OD.n - 1));
    else if (k == LV_KEY_UP && OD.n) select_row(OD.sel <= 0 ? 0 : OD.sel - 1);
    else if (k == LV_KEY_ENTER) on_open(NULL);
    else if (k == LV_KEY_ESC) wm_close(OD.w);
}
static void closed(wm_win_t *w) { (void)w; memset(&OD, 0, sizeof OD); }

void ui_open_dialog(const char *title, const char *app_name, const char *start_dir, const char *const *exts, ui_open_cb_t cb, void *arg)
{
    if (OD.w) wm_close(OD.w);              /* one at a time: the newest asker wins */
    memset(&OD, 0, sizeof OD);
    OD.exts = exts;
    OD.cb = cb;
    OD.arg = arg;
    wm_win_cfg_t c = { .title = title ? title : "Open", .x = -1, .w = 400, .h = 300, .app_name = app_name, .on_close = closed, .on_key = on_key };
    OD.w = wm_window(&c);
    OD.col = lv_obj_create(wm_content(OD.w));
    lv_obj_remove_style_all(OD.col);
    lv_obj_set_size(OD.col, LV_PCT(100), LV_PCT(100));
    ui_flex(OD.col, LV_FLEX_FLOW_COLUMN, 6, 10);
    OD.where_row = lv_obj_create(OD.col);
    lv_obj_remove_style_all(OD.where_row);
    lv_obj_set_size(OD.where_row, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(OD.where_row, LV_FLEX_FLOW_ROW, 8, 0);
    lv_obj_set_flex_align(OD.where_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    OD.list = ui_scrollview(OD.col, false);
    lv_obj_set_flex_grow(lv_obj_get_parent(OD.list), 1);
    lv_obj_set_style_bg_color(lv_obj_get_parent(OD.list), lv_color_hex(C_HI), 0);
    lv_obj_set_style_bg_opa(lv_obj_get_parent(OD.list), LV_OPA_COVER, 0);
    ui_flex(OD.list, LV_FLEX_FLOW_COLUMN, 0, 2);
    lv_obj_t *br = lv_obj_create(OD.col);
    lv_obj_remove_style_all(br);
    lv_obj_set_size(br, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(br, LV_FLEX_FLOW_ROW, 8, 0);
    lv_obj_set_flex_align(br, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    char show[96] = "Show: all files";
    if (exts) {
        size_t k = (size_t)snprintf(show, sizeof show, "Show:");
        for (int i = 0; exts[i] && k < sizeof show - 8; i++) k += (size_t)snprintf(show + k, sizeof show - k, "%s %s", i ? "," : "", exts[i]);
    }
    lv_obj_t *sl = ui_label(br, show, T5F_META, C_INK2);
    lv_obj_set_flex_grow(sl, 1);
    lv_obj_set_width(sl, 1);
    lv_label_set_long_mode(sl, LV_LABEL_LONG_MODE_DOTS);
    ui_button(br, "Cancel", false, on_cancel, NULL);
    OD.open_btn = ui_button(br, "Open", true, on_open, NULL);
    /* where to start: the folder asked for, else its volume, else the first volume */
    char d[200], real[220];
    snprintf(d, sizeof d, "%s", start_dir && start_dir[0] ? start_dir : "/sd");
    struct stat st;
    while (plat_path(d, real, sizeof real), stat(real, &st) != 0) {
        char *s = strrchr(d, '/');
        if (!s || s == d) { snprintf(d, sizeof d, "%s", plat_volume_present("/sd") ? "/sd" : "/data"); break; }
        *s = 0;
    }
    go(d);
}
