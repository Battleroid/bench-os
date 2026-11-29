// Files: the file manager. One window per folder, in list view (disclosure triangles,
// sortable columns, the sorted one shaded) or icon view. Tap selects, double-tap opens,
// tapping the name of a selected item renames it in place, long-press opens a contextual
// menu. Get Info, New Folder, Duplicate, Copy/Paste between volumes with a progress window,
// a Trash folder on each volume, and Empty Trash. Portable: POSIX dirent/stat via plat_path().
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "t5desk/app.h"
#include "t5desk/lrt.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

#define MAXE 200
#define MAXW 12
#define ROW_PT 19
#define TRASH "trash:"

typedef struct {
    char name[64];
    char path[192];          /* device path */
    bool dir, pkg;               /* pkg: a Lua app (a folder with manifest.toml) */
    long long size;
    time_t mtime;
    uint8_t depth;
} entry_t;
enum { V_LIST, V_ICONS };
enum { S_NAME, S_DATE, S_SIZE, S_KIND };

typedef struct fwin {
    wm_win_t *win;
    char path[160];           /* folder device path, or TRASH */
    entry_t *e;
    int n, sel, view, sort;
    lv_obj_t *body, *hdr, *list, *rename_ta;
    char expanded[8][160];
    int nexp;
    uint32_t tap_ms;
    int tap_i;
    bool was_selected;
    wm_item_t file[10], edit[5], view_items[7], special[1];
    wm_menu_t menus[4];
} fwin_t;

static fwin_t *s_open[MAXW];
static char s_clip[192];
static bool s_clip_cut;          /* Cut, then Paste moves */
static int rm_tree(const char *real_path);
static void refresh(fwin_t *f);
static void files_open_path(const char *path);
static void refresh_all(void);

/* ---- helpers ------------------------------------------------------------------------------ */
static const char *ext_of(const char *n) { const char *d = strrchr(n, '.'); return d ? d + 1 : ""; }
static bool ext_is(const char *n, const char *e) { return !strcasecmp(ext_of(n), e); }
static const char *base_name(const char *p) { const char *s = strrchr(p, '/'); return s && s[1] ? s + 1 : p; }
static void real(const char *dev, char *out, size_t n) { plat_path(dev, out, n); }
static void parent_of(const char *p, char *out, size_t n) { snprintf(out, n, "%s", p); char *s = strrchr(out, '/'); if (s && s != out) *s = 0; }

static const char *kind_of(const entry_t *e)
{
    if (e->pkg) return "Lua app";
    if (e->dir) return "folder";
    if (ext_is(e->name, "dash")) return "dashboard";
    if (ext_is(e->name, "csv")) return "data log";
    if (ext_is(e->name, "lua")) return "Lua script";
    if (ext_is(e->name, "txt") || ext_is(e->name, "md") || ext_is(e->name, "log")) return "text";
    if (ext_is(e->name, "wav") || ext_is(e->name, "mp3")) return "sound";
    if (ext_is(e->name, "jpg") || ext_is(e->name, "png") || ext_is(e->name, "bmp")) return "picture";
    if (ext_is(e->name, "avi")) return "movie";
    return "document";
}
static const char *icon_of(const entry_t *e)
{
    if (e->pkg) return "lua";
    if (e->dir) return "folder";
    if (ext_is(e->name, "dash")) return "dashboards";
    if (ext_is(e->name, "csv")) return "chart";
    if (ext_is(e->name, "lua")) return "lua";
    if (ext_is(e->name, "wav") || ext_is(e->name, "mp3")) return "sound";
    if (ext_is(e->name, "avi") || ext_is(e->name, "jpg") || ext_is(e->name, "png") || ext_is(e->name, "bmp")) return "media";
    return "doc";
}
static void fmt_size(char *b, size_t n, long long s, bool dir)
{
    if (dir) snprintf(b, n, "-");
    else if (s < 1024) snprintf(b, n, "%lld bytes", s);
    else if (s < 1024 * 1024) snprintf(b, n, "%.1f KB", s / 1024.0);
    else if (s < 1024LL * 1024 * 1024) snprintf(b, n, "%.1f MB", s / 1048576.0);
    else snprintf(b, n, "%.2f GB", s / 1073741824.0);
}
static void fmt_date(char *b, size_t n, time_t t)
{
    if (t < 1000000) { snprintf(b, n, "-"); return; }
    struct tm tm;
    localtime_r(&t, &tm);
    int h = tm.tm_hour % 12;
    snprintf(b, n, "%04d-%02d-%02d, %d:%02d %s", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, h ? h : 12, tm.tm_min, tm.tm_hour < 12 ? "AM" : "PM");
}
static void vol_root(const char *path, char *out, size_t n)
{
    const char *s = strchr(path + 1, '/');
    size_t len = s ? (size_t)(s - path) : strlen(path);
    snprintf(out, n, "%.*s", (int)len, path);
}
static bool exists(const char *dev) { char r[220]; struct stat st; real(dev, r, sizeof r); return stat(r, &st) == 0; }
static bool unique_name(const char *dir, const char *want, char *out, size_t n)
{
    snprintf(out, n, "%s/%s", dir, want);
    if (!exists(out)) return true;
    const char *dot = strrchr(want, '.');
    int stem = dot && dot != want ? (int)(dot - want) : (int)strlen(want);
    for (int k = 2; k < 100; k++) {
        snprintf(out, n, "%s/%.*s %d%s", dir, stem, want, k, dot && dot != want ? dot : "");
        if (!exists(out)) return true;
    }
    return false;
}
static void oops(const char *title, const char *why)
{
    static const char *const ok[] = { "OK" };
    wm_alert_kind(WM_STOP, title, why, ok, 1, 0, NULL, NULL);
}

/* ---- listing ------------------------------------------------------------------------------ */
static int cmp_sort;
static int entry_cmp(const void *a, const void *b)
{
    const entry_t *x = a, *y = b;
    switch (cmp_sort) {
    case S_DATE: if (x->mtime != y->mtime) return x->mtime < y->mtime ? 1 : -1; break;
    case S_SIZE: if (x->size != y->size) return x->size < y->size ? 1 : -1; break;
    case S_KIND: { int c = strcmp(kind_of(x), kind_of(y)); if (c) return c; break; }
    }
    return strcasecmp(x->name, y->name);
}
static bool is_expanded(fwin_t *f, const char *p) { for (int i = 0; i < f->nexp; i++) if (!strcmp(f->expanded[i], p)) return true; return false; }

/* Reads one folder into arr at *n, sorted, recursing into the window's expanded folders in
 * list view. Small stack per level: the buffers are static (done with before recursing) and
 * each nested listing gets its own heap array. */
static void load_dir(fwin_t *f, entry_t *arr, int *n, const char *dev, int depth)
{
    static char r[220], p[300];
    real(dev, r, sizeof r);
    DIR *d = opendir(r);
    if (!d) return;
    int start = *n;
    struct dirent *de;
    while ((de = readdir(d)) && *n < MAXE) {
        if (de->d_name[0] == '.') continue;          /* hides . .. .Trash and dotfiles */
        entry_t *e = &arr[*n];
        snprintf(e->name, sizeof e->name, "%s", de->d_name);
        snprintf(e->path, sizeof e->path, "%s/%s", dev, de->d_name);
        snprintf(p, sizeof p, "%s/%s", r, de->d_name);
        struct stat st;
        if (stat(p, &st) == 0) { e->dir = S_ISDIR(st.st_mode); e->size = st.st_size; e->mtime = st.st_mtime; }
        else { e->dir = de->d_type == DT_DIR; e->size = 0; e->mtime = 0; }
        e->depth = depth;
        e->pkg = false;
        if (e->dir) { snprintf(p, sizeof p, "%s/%s/manifest.toml", r, de->d_name); e->pkg = stat(p, &st) == 0; }
        (*n)++;
    }
    closedir(d);
    cmp_sort = f->sort;
    qsort(arr + start, *n - start, sizeof *arr, entry_cmp);
    if (f->view != V_LIST || depth >= 4) return;
    /* splice in the contents of expanded folders, walking backwards so indexes stay valid */
    for (int i = *n - 1; i >= start; i--) {
        if (!arr[i].dir || !is_expanded(f, arr[i].path)) continue;
        entry_t *sub = lv_malloc(sizeof(entry_t) * MAXE);
        if (!sub) continue;
        int sn = 0;
        load_dir(f, sub, &sn, arr[i].path, depth + 1);
        int k = LV_MIN(sn, MAXE - *n);
        memmove(&arr[i + 1 + k], &arr[i + 1], sizeof(entry_t) * (*n - i - 1));
        memcpy(&arr[i + 1], sub, sizeof(entry_t) * k);
        *n += k;
        lv_free(sub);
    }
}
static void load(fwin_t *f)
{
    f->n = 0;
    if (strcmp(f->path, TRASH)) { load_dir(f, f->e, &f->n, f->path, 0); return; }
    const plat_volume_t *v;
    int nv = plat_volumes(&v);
    for (int i = 0; i < nv; i++) { char t[64]; snprintf(t, sizeof t, "%s/.Trash", v[i].path); load_dir(f, f->e, &f->n, t, 0); }
}
static void update_info(fwin_t *f)
{
    char root[32], b[96];
    uint64_t tot, fr;
    int top = 0;
    for (int i = 0; i < f->n; i++) if (!f->e[i].depth) top++;
    if (!strcmp(f->path, TRASH)) { snprintf(b, sizeof b, "%d item%s", top, top == 1 ? "" : "s"); wm_set_info(f->win, b); return; }
    vol_root(f->path, root, sizeof root);
    if (plat_volume_space(root, &tot, &fr)) {
        if (fr > 1e9) snprintf(b, sizeof b, "%d item%s, %.2f GB available", top, top == 1 ? "" : "s", fr / 1e9);
        else snprintf(b, sizeof b, "%d item%s, %.1f MB available", top, top == 1 ? "" : "s", fr / 1e6);
    } else snprintf(b, sizeof b, "%d items", top);
    wm_set_info(f->win, b);
}

/* ---- opening -------------------------------------------------------------------------------- */
static void oops(const char *title, const char *why);
static void open_entry(fwin_t *f, int i)
{
    entry_t *e = &f->e[i];
    if (e->pkg) { lrt_launch(e->path); return; }
    if (e->dir) { files_open_path(e->path); return; }
    if (ext_is(e->name, "dash")) {
        char n[64];
        snprintf(n, sizeof n, "%.*s", (int)(strlen(e->name) - 5), e->name);
        app_open("dashboards", n);
        return;
    }
    if (ext_is(e->name, "txt") || ext_is(e->name, "csv") || ext_is(e->name, "md") || ext_is(e->name, "lua") || ext_is(e->name, "log")) {
        if (ext_is(e->name, "lua") && app_open("editor", e->path)) return;
        app_open("notes", e->path);
        return;
    }
    if (ext_is(e->name, "wav") || ext_is(e->name, "mp3") || ext_is(e->name, "avi")) { app_open("player", e->path); return; }
    if (ext_is(e->name, "jpg") || ext_is(e->name, "jpeg") || ext_is(e->name, "png") || ext_is(e->name, "bmp")) { app_open("picture", e->path); return; }
    char m[140];
    snprintf(m, sizeof m, "\"%s\" is a %s, and no Bench OS app opens that kind of file yet.", e->name, kind_of(e));
    oops("This file can't be opened.", m);
}

/* ---- selection, painting ---------------------------------------------------------------------- */
static lv_obj_t *item_obj(fwin_t *f, int i)
{
    uint32_t n = lv_obj_get_child_count(f->list);
    for (uint32_t k = 0; k < n; k++) { lv_obj_t *o = lv_obj_get_child(f->list, k); if ((int)(intptr_t)lv_obj_get_user_data(o) == i + 1) return o; }
    return NULL;
}
static lv_obj_t *name_label(fwin_t *f, lv_obj_t *item) { return lv_obj_get_child(item, f->view == V_LIST ? 2 : 1); }
static void paint_sel(fwin_t *f)
{
    uint32_t n = lv_obj_get_child_count(f->list);
    for (uint32_t k = 0; k < n; k++) {
        lv_obj_t *o = lv_obj_get_child(f->list, k);
        int i = (int)(intptr_t)lv_obj_get_user_data(o) - 1;
        if (i < 0) continue;
        lv_obj_t *nm = name_label(f, o);
        bool on = i == f->sel;
        lv_obj_set_style_bg_color(nm, lv_color_hex(on ? C_INK : C_HI), 0);
        lv_obj_set_style_bg_opa(nm, on || f->view == V_ICONS ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(nm, lv_color_hex(on ? C_HI : C_INK), 0);
        lv_obj_t *ic = lv_obj_get_child(o, f->view == V_LIST ? 1 : 0);
        lv_obj_set_style_image_recolor(ic, lv_color_hex(C_INK), 0);
        lv_obj_set_style_image_recolor_opa(ic, on ? LV_OPA_40 : LV_OPA_TRANSP, 0);
    }
}
static void menus_sync(fwin_t *f);
static void select_i(fwin_t *f, int i) { f->sel = i; paint_sel(f); menus_sync(f); }

/* ---- rename in place ------------------------------------------------------------------------------ */
static bool do_rename(const char *from, const char *new_name)
{
    if (!*new_name || strchr(new_name, '/') || new_name[0] == '.') { oops("That name can't be used.", "Names can't be empty, start with a dot, or contain a slash."); return false; }
    char dir[192], to[260], rf[260], rt[280];
    parent_of(from, dir, sizeof dir);
    snprintf(to, sizeof to, "%s/%s", dir, new_name);
    if (!strcmp(from, to)) return true;
    if (exists(to)) { oops("That name is taken.", "Another item in this folder already has that name. Choose a different one."); return false; }
    real(from, rf, sizeof rf);
    real(to, rt, sizeof rt);
    if (rename(rf, rt) != 0) { oops("The item couldn't be renamed.", strerror(errno)); return false; }
    return true;
}
static void rename_end(fwin_t *f, bool commit)
{
    if (!f->rename_ta) return;
    lv_obj_t *ta = f->rename_ta;
    f->rename_ta = NULL;
    char name[64];
    snprintf(name, sizeof name, "%s", lv_textarea_get_text(ta));
    int i = f->sel;
    lv_obj_delete_async(ta);
    if (commit && i >= 0 && i < f->n && do_rename(f->e[i].path, name)) refresh_all();
    else refresh(f);
}
static void rename_event(lv_event_t *e)
{
    fwin_t *f = lv_event_get_user_data(e);
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_READY) rename_end(f, true);
    else if (c == LV_EVENT_CANCEL) rename_end(f, false);
    else if (c == LV_EVENT_KEY && lv_event_get_key(e) == LV_KEY_ESC) rename_end(f, false);
}
static void rename_begin(fwin_t *f)
{
    if (f->sel < 0 || f->rename_ta || !strcmp(f->path, TRASH)) return;
    lv_obj_t *item = item_obj(f, f->sel);
    if (!item) return;
    lv_obj_t *nm = name_label(f, item);
    lv_area_t a;
    lv_obj_get_coords(nm, &a);
    lv_obj_t *ta = ui_field(lv_layer_top(), f->e[f->sel].name, LV_MAX(120, PX2PT(a.x2 - a.x1) + 30));
    lv_obj_set_pos(ta, a.x1 - PT(3), a.y1 - PT(4));
    lv_textarea_set_cursor_pos(ta, LV_TEXTAREA_CURSOR_LAST);
    lv_obj_add_event_cb(ta, rename_event, LV_EVENT_ALL, f);
    lv_group_t *g = lv_group_get_default();
    if (g) { lv_group_add_obj(g, ta); lv_group_focus_obj(ta); }
    lv_obj_add_state(ta, LV_STATE_FOCUSED);
    f->rename_ta = ta;
}

/* ---- actions (declared for the menus) ------------------------------------------------------------- */
static void act_open(void *a) { fwin_t *f = a; if (f->sel >= 0) open_entry(f, f->sel); }
static void act_info(void *a);
static void act_contents(void *a) { fwin_t *f = a; if (f->sel >= 0 && f->e[f->sel].dir) files_open_path(f->e[f->sel].path); }
static void act_rename(void *a) { rename_begin(a); }
static void act_duplicate(void *a);
static void act_trash(void *a);
static void act_new_folder(void *a);
static void act_list(void *a);
static void act_icons(void *a);
static void act_copy(void *a);
static void act_cut(void *a);
static void act_paste(void *a);

static void item_context(fwin_t *f, int x, int y)
{
    bool trash = !strcmp(f->path, TRASH), dir = f->e[f->sel].dir;
    wm_item_t it[] = {
        { .label = "Open", .fn = act_open, .arg = f },
        { .label = "Show Contents", .fn = act_contents, .arg = f, .disabled = !f->e[f->sel].pkg },
        { 0 },
        { .label = "Get Info...", .fn = act_info, .arg = f },
        { .label = "Rename", .fn = act_rename, .arg = f, .disabled = trash },
        { .label = "Duplicate", .fn = act_duplicate, .arg = f, .disabled = trash },
        { .label = "Cut", .fn = act_cut, .arg = f, .disabled = trash },
        { .label = "Copy", .fn = act_copy, .arg = f },
        { 0 },
        { .label = "Move to Trash", .fn = act_trash, .arg = f, .disabled = trash },
    };
    wm_context_menu(it, 10, x, y);
    (void)dir;
}
static void bg_context(fwin_t *f, int x, int y)
{
    bool trash = !strcmp(f->path, TRASH);
    wm_item_t it[] = {
        { .label = "New Folder", .fn = act_new_folder, .arg = f, .disabled = trash },
        { .label = "Paste", .fn = act_paste, .arg = f, .disabled = !s_clip[0] || trash },
        { 0 },
        { .label = "as Icons", .fn = act_icons, .arg = f, .checked = f->view == V_ICONS },
        { .label = "as List", .fn = act_list, .arg = f, .checked = f->view == V_LIST },
    };
    wm_context_menu(it, 5, x, y);
}

/* ---- items --------------------------------------------------------------------------------- */
static void on_item(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_current_target_obj(e);
    fwin_t *f = lv_event_get_user_data(e);
    int i = (int)(intptr_t)lv_obj_get_user_data(o) - 1;
    lv_event_code_t c = lv_event_get_code(e);
    if (i < 0 || i >= f->n) return;
    if (c == LV_EVENT_PRESSED) {
        if (f->rename_ta) rename_end(f, true);
        f->was_selected = f->sel == i;
        select_i(f, i);
    } else if (c == LV_EVENT_LONG_PRESSED) {
        f->tap_i = -1;
        lv_point_t p;
        lv_indev_get_point(lv_indev_active(), &p);
        item_context(f, p.x, p.y);
    } else if (c == LV_EVENT_SHORT_CLICKED) {
        if (f->tap_i == i && lv_tick_elaps(f->tap_ms) < 450) { f->tap_i = -1; plat_sound("open"); open_entry(f, i); return; }
        /* a tap on the name of an item that was already selected starts a rename */
        if (f->was_selected) {
            lv_point_t p;
            lv_indev_get_point(lv_indev_active(), &p);
            lv_area_t a;
            lv_obj_get_coords(name_label(f, o), &a);
            if (p.x >= a.x1 - PT(4) && p.x <= a.x2 + PT(4) && p.y >= a.y1 - PT(4) && p.y <= a.y2 + PT(4)) { f->tap_i = -1; rename_begin(f); return; }
        }
        f->tap_i = i;
        f->tap_ms = lv_tick_get();
    }
}
static void on_bg(lv_event_t *e)
{
    fwin_t *f = lv_event_get_user_data(e);
    if (lv_event_get_target_obj(e) != f->list) return;
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) { if (f->rename_ta) rename_end(f, true); select_i(f, -1); }
    else if (c == LV_EVENT_LONG_PRESSED) {
        lv_point_t p;
        lv_indev_get_point(lv_indev_active(), &p);
        bg_context(f, p.x, p.y);
    }
}
static void on_disclose(lv_event_t *e)
{
    fwin_t *f = lv_event_get_user_data(e);
    int i = (int)(intptr_t)lv_obj_get_user_data(lv_obj_get_parent(lv_event_get_current_target_obj(e))) - 1;
    if (i < 0 || i >= f->n) return;
    const char *p = f->e[i].path;
    int k;
    for (k = 0; k < f->nexp; k++) if (!strcmp(f->expanded[k], p)) break;
    if (k < f->nexp) { memmove(f->expanded[k], f->expanded[k + 1], sizeof f->expanded[0] * (f->nexp - k - 1)); f->nexp--; }
    else if (f->nexp < 8) snprintf(f->expanded[f->nexp++], sizeof f->expanded[0], "%s", p);
    plat_sound("click");
    refresh(f);
}

/* list view: header of column buttons, rows with the sorted column shaded */
static const char *const COLS[] = { "Name", "Date Modified", "Size", "Kind" };
static const int COL_SORT[] = { S_NAME, S_DATE, S_SIZE, S_KIND };
static void col_widths(fwin_t *f, int *w)
{
    int cw;
    wm_content_size(f->win, &cw, NULL);
    int avail = cw - 16 - 2;
    w[1] = avail >= 420 ? 140 : 0;
    w[2] = 70;
    w[3] = avail >= 330 ? 80 : 0;
    w[0] = avail - w[1] - w[2] - w[3];
}
static void on_header(lv_event_t *e)
{
    fwin_t *f = lv_event_get_user_data(e);
    f->sort = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target_obj(e));
    refresh(f);
}
static lv_obj_t *cell(lv_obj_t *row, const char *text, int w_pt, uint32_t bg)
{
    lv_obj_t *l = ui_label(row, text, T5F_META, C_INK);
    lv_obj_set_size(l, PT(w_pt), LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_pad_left(l, PT(6), 0);
    lv_obj_set_style_pad_top(l, PT(3), 0);
    lv_obj_set_style_bg_color(l, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    return l;
}
static lv_obj_t *list_frame(fwin_t *f)
{
    lv_obj_t *wrap = lv_obj_create(f->body);
    lv_obj_remove_style_all(wrap);
    lv_obj_set_width(wrap, LV_PCT(100));
    lv_obj_set_flex_grow(wrap, 1);
    lv_obj_remove_flag(wrap, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *l = ui_scrollview(wrap, false);
    lv_obj_set_style_bg_color(l, lv_color_hex(C_HI), 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(l, on_bg, LV_EVENT_ALL, f);
    return l;
}
static void build_list(fwin_t *f)
{
    int w[4];
    col_widths(f, w);
    f->hdr = lv_obj_create(f->body);
    lv_obj_remove_style_all(f->hdr);
    lv_obj_set_size(f->hdr, LV_PCT(100), PT(17));
    lv_obj_set_layout(f->hdr, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(f->hdr, LV_FLEX_FLOW_ROW);
    lv_obj_remove_flag(f->hdr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_border_color(f->hdr, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(f->hdr, ui_hair(), 0);
    lv_obj_set_style_border_side(f->hdr, LV_BORDER_SIDE_BOTTOM, 0);
    for (int c = 0; c < 4; c++) {
        if (!w[c]) continue;
        lv_obj_t *h = lv_obj_create(f->hdr);
        lv_obj_remove_style_all(h);
        lv_obj_set_size(h, PT(w[c]), LV_PCT(100));
        bool sorted = f->sort == COL_SORT[c];
        lv_obj_set_style_bg_color(h, lv_color_hex(sorted ? 0xa8a8a8 : C_FACE), 0);
        lv_obj_set_style_bg_opa(h, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(h, lv_color_hex(C_SH), 0);
        lv_obj_set_style_border_width(h, ui_hair(), 0);
        lv_obj_set_style_border_side(h, LV_BORDER_SIDE_RIGHT, 0);
        lv_obj_add_flag(h, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(h, (void *)(intptr_t)COL_SORT[c]);
        lv_obj_add_event_cb(h, on_header, LV_EVENT_CLICKED, f);
        ui_sounds(h);
        ui_bevel(h, false);
        lv_obj_t *l = ui_label(h, COLS[c], T5F_BODY, C_INK);              /* list headers: the small list font, as OS 9 */
        lv_obj_align(l, c == 0 ? LV_ALIGN_CENTER : LV_ALIGN_LEFT_MID, c == 0 ? 0 : PT(6), 0);
    }
    lv_obj_t *corner = ui_box(f->hdr, 0, 0, 16, -1, C_FACE);   /* above the scroll bar */
    lv_obj_set_height(corner, LV_PCT(100));
    lv_obj_set_flex_grow(corner, 1);
    ui_bevel(corner, false);
    lv_obj_t *dir = ui_glyph(corner, UI_GLYPH_UP, 8, 6);                 /* the sort direction, in the corner box */
    lv_obj_center(dir);
    f->list = list_frame(f);
    lv_obj_set_layout(f->list, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(f->list, LV_FLEX_FLOW_COLUMN);
    bool trash = !strcmp(f->path, TRASH);
    for (int i = 0; i < f->n; i++) {
        entry_t *en = &f->e[i];
        lv_obj_t *row = lv_obj_create(f->list);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, LV_PCT(100), PT(ROW_PT));
        lv_obj_set_layout(row, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_user_data(row, (void *)(intptr_t)(i + 1));
        /* name column (children 0..3): triangle, icon, name, filler; then the other columns */
        lv_obj_t *tri;
        if (en->dir && !trash) {
            tri = ui_glyph(row, is_expanded(f, en->path) ? UI_GLYPH_DISCLOSE_D : UI_GLYPH_DISCLOSE_R, 10, 10);
            lv_obj_set_style_text_color(tri, lv_color_hex(C_INK2), 0);
            lv_obj_add_flag(tri, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_ext_click_area(tri, PT(12));
            lv_obj_add_event_cb(tri, on_disclose, LV_EVENT_CLICKED, f);
        } else tri = ui_glyph(row, -1, 10, 10);
        lv_obj_set_style_margin_left(tri, PT(4 + 14 * en->depth), 0);
        lv_obj_t *ic = wm_icon(row, icon_of(en), 16);
        lv_obj_remove_flag(ic, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_margin_left(ic, PT(4), 0);
        lv_obj_t *nm = ui_label(row, en->name, T5F_BODY, C_INK);
        lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_max_width(nm, PT(LV_MAX(40, w[0] - 44 - 14 * en->depth)), 0);
        lv_obj_set_style_pad_hor(nm, PT(2), 0);
        lv_obj_set_style_margin_left(nm, PT(4), 0);
        lv_obj_t *fill = ui_box(row, 0, 0, 0, 1, C_HI);
        lv_obj_set_style_bg_opa(fill, LV_OPA_TRANSP, 0);
        lv_obj_set_flex_grow(fill, 1);
        uint32_t shade = 0xe8e8e8;
        char b[48];
        if (w[1]) { fmt_date(b, sizeof b, en->mtime); cell(row, b, w[1], f->sort == S_DATE ? shade : C_HI); }
        fmt_size(b, sizeof b, en->size, en->dir);
        cell(row, b, w[2], f->sort == S_SIZE ? shade : C_HI);
        if (w[3]) cell(row, kind_of(en), w[3], f->sort == S_KIND ? shade : C_HI);
        lv_obj_add_event_cb(row, on_item, LV_EVENT_ALL, f);
    }
    if (!f->n) {
        lv_obj_t *l = ui_label(f->list, trash ? "The Trash is empty." : "This folder is empty.", T5F_BODY, C_INK2);
        lv_obj_set_style_margin_all(l, PT(10), 0);
    }
}
static void build_icons(fwin_t *f)
{
    f->list = list_frame(f);
    lv_obj_set_layout(f->list, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(f->list, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_all(f->list, PT(8), 0);
    lv_obj_set_style_pad_row(f->list, PT(10), 0);
    lv_obj_set_style_pad_column(f->list, PT(4), 0);
    for (int i = 0; i < f->n; i++) {
        entry_t *en = &f->e[i];
        lv_obj_t *c = lv_obj_create(f->list);
        lv_obj_remove_style_all(c);
        lv_obj_set_size(c, PT(84), LV_SIZE_CONTENT);
        lv_obj_set_layout(c, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(c, PT(2), 0);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_user_data(c, (void *)(intptr_t)(i + 1));
        lv_obj_t *ic = wm_icon(c, icon_of(en), 32);
        lv_obj_remove_flag(ic, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t *nm = ui_label(c, en->name, T5F_META, C_INK);
        lv_obj_set_style_max_width(nm, PT(84), 0);
        lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_pad_hor(nm, PT(2), 0);
        lv_obj_add_event_cb(c, on_item, LV_EVENT_ALL, f);
    }
}

static void menus_sync(fwin_t *f)
{
    f->view_items[0].checked = f->view == V_ICONS;
    f->view_items[1].checked = f->view == V_LIST;
    for (int k = 0; k < 4; k++) f->view_items[3 + k].checked = f->sort == k;
    bool none = f->sel < 0 || f->sel >= f->n, trash = !strcmp(f->path, TRASH), dir = !none && f->e[f->sel].dir;
    f->file[0].disabled = trash;
    f->file[1].disabled = none;
    f->file[3].disabled = none;
    f->file[4].disabled = none || trash;
    f->file[5].disabled = none || trash;
    f->file[7].disabled = none || trash;
    f->edit[0].disabled = none || trash;
    f->edit[1].disabled = none;
    f->edit[2].disabled = !s_clip[0] || trash;
    f->edit[4].disabled = none || trash;
    (void)dir;
}

static void refresh(fwin_t *f)
{
    char keep[192] = "";
    if (f->sel >= 0 && f->sel < f->n) snprintf(keep, sizeof keep, "%s", f->e[f->sel].path);
    load(f);
    f->sel = -1;
    for (int i = 0; keep[0] && i < f->n; i++) if (!strcmp(f->e[i].path, keep)) f->sel = i;
    f->tap_i = -1;
    lv_obj_clean(f->body);
    if (f->view == V_LIST) build_list(f); else build_icons(f);
    paint_sel(f);
    update_info(f);
    menus_sync(f);
}
static void refresh_all(void) { for (int i = 0; i < MAXW; i++) if (s_open[i]) refresh(s_open[i]); }

/* ---- copying and moving with a progress window -------------------------------------------------------
 * The source tree is listed first (folders before their contents), then copied a chunk per
 * timer tick so the desktop keeps running. A move across volumes deletes the source after a
 * complete copy; within one volume it's a plain rename. */
#define MAXJOBS 400
typedef struct { char src[220], dst[260]; bool dir; long long size; } job_t;
typedef struct {
    job_t *jobs;
    int n, cur;
    FILE *in, *out;
    long long total, done;
    bool move, failed;
    char *buf;                   /* copy chunk, PSRAM */
    char root_src[220], root_dst[260], name[64];
    wm_win_t *w;
    lv_obj_t *bar, *lab;
    lv_timer_t *t;
} copy_t;

static bool list_tree(copy_t *c, const char *rs, const char *rd)
{
    struct stat st;
    if (stat(rs, &st) != 0 || c->n >= MAXJOBS) return false;
    job_t *j = &c->jobs[c->n++];
    snprintf(j->src, sizeof j->src, "%s", rs);
    snprintf(j->dst, sizeof j->dst, "%s", rd);
    j->dir = S_ISDIR(st.st_mode);
    j->size = j->dir ? 0 : st.st_size;
    c->total += j->size;
    if (!j->dir) return true;
    DIR *d = opendir(rs);
    struct dirent *de;
    bool ok = true;
    while (ok && d && (de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char s2[220], d2[260];
        snprintf(s2, sizeof s2, "%s/%s", rs, de->d_name);
        snprintf(d2, sizeof d2, "%s/%s", rd, de->d_name);
        ok = list_tree(c, s2, d2);
    }
    if (d) closedir(d);
    return ok;
}
static void copy_finish(copy_t *c, bool ok)
{
    if (c->in) fclose(c->in);
    if (c->out) fclose(c->out);
    c->in = c->out = NULL;
    if (ok && c->move) rm_tree(c->root_src);
    if (!ok && !c->move) rm_tree(c->root_dst);      /* a stopped copy leaves nothing half-made */
    lv_timer_delete(c->t);
    wm_close(c->w);
    lv_free(c->jobs);
    plat_realloc(c->buf, 0);
    lv_free(c);
    refresh_all();
}
static void copy_tick(lv_timer_t *t)
{
    copy_t *c = lv_timer_get_user_data(t);
    enum { CHUNK = 16384 };
    char *buf = c->buf;
    for (int k = 0; k < 4; k++) {
        if (!c->in) {
            if (c->cur >= c->n) { copy_finish(c, true); return; }
            job_t *j = &c->jobs[c->cur];
            if (j->dir) {
                if (mkdir(j->dst, 0775) != 0 && errno != EEXIST) { oops("The copy stopped.", "A folder couldn't be made. The disk may be full or read-only."); copy_finish(c, false); return; }
                c->cur++;
                continue;
            }
            c->in = fopen(j->src, "rb");
            c->out = c->in ? fopen(j->dst, "wb") : NULL;
            if (!c->in || !c->out) { oops("The copy stopped.", strerror(errno)); copy_finish(c, false); return; }
            snprintf(c->name, sizeof c->name, "%s", base_name(j->src));
        }
        size_t n = fread(buf, 1, CHUNK, c->in);
        if (n && fwrite(buf, 1, n, c->out) != n) { oops("The copy stopped.", "The disk is full or was removed."); copy_finish(c, false); return; }
        c->done += n;
        if (n < CHUNK) { fclose(c->in); fclose(c->out); c->in = c->out = NULL; c->cur++; }
    }
    ui_progress_set(c->bar, c->total ? (int)(c->done * 100 / c->total) : 100);
    char b[120], s1[24], s2[24];
    fmt_size(s1, sizeof s1, c->done, false);
    fmt_size(s2, sizeof s2, c->total, false);
    snprintf(b, sizeof b, "%s \"%s\" \xc2\xb7 %s of %s", c->move ? "Moving" : "Copying", c->name, s1, s2);
    lv_label_set_text(c->lab, b);
}
static void on_copy_stop(lv_event_t *e) { copy_finish(lv_event_get_user_data(e), false); }

static void start_copy(const char *src, const char *dst_dir, bool move)
{
    char dst[260], rs[220], rd[280];
    if (!strncmp(dst_dir, src, strlen(src)) && (dst_dir[strlen(src)] == '/' || !dst_dir[strlen(src)])) {
        oops("A folder can't go inside itself.", "Choose a destination outside the folder you're copying.");
        return;
    }
    char sdir[192];
    parent_of(src, sdir, sizeof sdir);
    if (move && !strcmp(sdir, dst_dir)) return;                      /* already there */
    if (!unique_name(dst_dir, base_name(src), dst, sizeof dst)) return;
    real(src, rs, sizeof rs);
    real(dst, rd, sizeof rd);
    char va[32], vb[32];
    vol_root(src, va, sizeof va);
    vol_root(dst_dir, vb, sizeof vb);
    if (move && !strcmp(va, vb)) {                                   /* same volume: rename */
        if (rename(rs, rd) != 0) oops("The item couldn't be moved.", strerror(errno));
        refresh_all();
        return;
    }
    copy_t *c = lv_malloc_zeroed(sizeof *c);
    c->jobs = lv_malloc(sizeof(job_t) * MAXJOBS);
    c->buf = plat_realloc(NULL, 16384);
    if (!c->jobs || !c->buf) { lv_free(c->jobs); plat_realloc(c->buf, 0); lv_free(c); return; }
    c->move = move;
    snprintf(c->root_src, sizeof c->root_src, "%s", rs);
    snprintf(c->root_dst, sizeof c->root_dst, "%s", rd);
    if (!list_tree(c, rs, rd)) {
        lv_free(c->jobs);
        lv_free(c);
        oops("That's too much to copy at once.", "Bench OS copies up to 400 items at a time. Copy the folders inside it one by one.");
        return;
    }
    uint64_t tot, fr;
    if (plat_volume_space(vb, &tot, &fr) && (uint64_t)c->total > fr) {
        char m[120], s[24];
        fmt_size(s, sizeof s, c->total, false);
        snprintf(m, sizeof m, "It needs %s, and there isn't that much free space there.", s);
        lv_free(c->jobs);
        lv_free(c);
        oops("There isn't enough room.", m);
        return;
    }
    snprintf(c->name, sizeof c->name, "%s", base_name(src));
    wm_win_cfg_t wc = { .title = move ? "Move" : "Copy", .x = -1, .w = 340, .h = 110, .app_name = "Files" };
    c->w = wm_window(&wc);
    lv_obj_t *b = wm_content(c->w);
    ui_flex(b, LV_FLEX_FLOW_COLUMN, 8, 10);
    c->lab = ui_label(b, c->name, T5F_BODY, C_INK);
    lv_obj_t *r = lv_obj_create(b);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(r, LV_FLEX_FLOW_ROW, 12, 0);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    c->bar = ui_progress(r, 200);
    ui_button(r, "Stop", false, on_copy_stop, c);
    c->t = lv_timer_create(copy_tick, 10, c);
}

/* ---- actions ------------------------------------------------------------------------------------- */
static void act_new_folder(void *a)
{
    fwin_t *f = a;
    char p[220], r[240];
    if (!strcmp(f->path, TRASH) || !unique_name(f->path, "untitled folder", p, sizeof p)) return;
    real(p, r, sizeof r);
    if (mkdir(r, 0775) != 0) { oops("A folder couldn't be made here.", strerror(errno)); return; }
    refresh(f);
    for (int i = 0; i < f->n; i++) if (!strcmp(f->e[i].path, p)) { select_i(f, i); rename_begin(f); break; }
}
static void clip_set(fwin_t *f, bool cut)
{
    if (f->sel < 0) return;
    snprintf(s_clip, sizeof s_clip, "%s", f->e[f->sel].path);
    s_clip_cut = cut;
    for (int i = 0; i < MAXW; i++) if (s_open[i]) menus_sync(s_open[i]);
}
static void act_copy(void *a) { clip_set(a, false); }
static void act_cut(void *a) { if (strcmp(((fwin_t *)a)->path, TRASH)) clip_set(a, true); }
static void act_paste(void *a)
{
    fwin_t *f = a;
    if (!s_clip[0] || !strcmp(f->path, TRASH)) return;
    if (!exists(s_clip)) { s_clip[0] = 0; oops("The item isn't there any more.", "It was moved, renamed or deleted after you copied it."); return; }
    start_copy(s_clip, f->path, s_clip_cut);
    if (s_clip_cut) s_clip[0] = 0;               /* a moved item can be pasted once */
}
static void act_duplicate(void *a) { fwin_t *f = a; if (f->sel >= 0) { char d[192]; parent_of(f->e[f->sel].path, d, sizeof d); start_copy(f->e[f->sel].path, d, false); } }
static void act_trash(void *a)
{
    fwin_t *f = a;
    if (f->sel < 0 || !strcmp(f->path, TRASH)) return;
    char root[32], tdir[64], dst[260], rs[220], rd[280];
    vol_root(f->e[f->sel].path, root, sizeof root);
    snprintf(tdir, sizeof tdir, "%s/.Trash", root);
    real(tdir, rd, sizeof rd);
    plat_mkdir(rd);
    if (!unique_name(tdir, f->e[f->sel].name, dst, sizeof dst)) return;
    real(f->e[f->sel].path, rs, sizeof rs);
    real(dst, rd, sizeof rd);
    if (rename(rs, rd) != 0) { oops("That couldn't be moved to the Trash.", strerror(errno)); return; }
    plat_sound("trash");
    f->sel = -1;
    refresh_all();
}
static void act_list(void *a) { fwin_t *f = a; f->view = V_LIST; refresh(f); }
static void act_icons(void *a) { fwin_t *f = a; f->view = V_ICONS; refresh(f); }
static void act_sort(fwin_t *f, int s) { f->sort = s; refresh(f); }
static void act_sort_name(void *a) { act_sort(a, S_NAME); }
static void act_sort_date(void *a) { act_sort(a, S_DATE); }
static void act_sort_size(void *a) { act_sort(a, S_SIZE); }
static void act_sort_kind(void *a) { act_sort(a, S_KIND); }
static void act_close(void *a) { wm_close(((fwin_t *)a)->win); }

/* Empty Trash: every volume's .Trash */
static int rm_tree(const char *r)
{
    struct stat st;
    if (stat(r, &st) != 0) return 0;          /* no symlinks on FAT or LittleFS */
    int n = 0;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(r);
        struct dirent *de;
        while (d && (de = readdir(d))) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            char p[300];
            snprintf(p, sizeof p, "%s/%s", r, de->d_name);
            n += rm_tree(p);
        }
        if (d) closedir(d);
        rmdir(r);
    } else { remove(r); n = 1; }
    return n;
}
static int trash_count(long long *bytes)
{
    const plat_volume_t *v;
    int nv = plat_volumes(&v), n = 0;
    *bytes = 0;
    for (int i = 0; i < nv; i++) {
        char t[64], r[200];
        snprintf(t, sizeof t, "%s/.Trash", v[i].path);
        real(t, r, sizeof r);
        DIR *d = opendir(r);
        struct dirent *de;
        while (d && (de = readdir(d))) {
            if (de->d_name[0] == '.') continue;
            char p[300];
            struct stat st;
            snprintf(p, sizeof p, "%s/%s", r, de->d_name);
            if (stat(p, &st) == 0) *bytes += st.st_size;
            n++;
        }
        if (d) closedir(d);
    }
    return n;
}
static void empty_answer(int b, void *a)
{
    (void)a;
    if (b != 1) return;
    const plat_volume_t *v;
    int nv = plat_volumes(&v);
    for (int i = 0; i < nv; i++) { char t[64], r[200]; snprintf(t, sizeof t, "%s/.Trash", v[i].path); real(t, r, sizeof r); rm_tree(r); }
    plat_sound("trash");
    refresh_all();
}
static void act_empty_trash(void *a)
{
    (void)a;
    long long bytes;
    int n = trash_count(&bytes);
    static const char *const ok[] = { "OK" };
    if (!n) { wm_alert_kind(WM_NOTE, "The Trash is empty.", NULL, ok, 1, 0, NULL, NULL); return; }
    char m[140], sz[24];
    fmt_size(sz, sizeof sz, bytes, false);
    snprintf(m, sizeof m, "This permanently removes %d item%s (%s). You can't undo this.", n, n == 1 ? "" : "s", sz);
    static const char *const btn[] = { "Cancel", "Empty Trash" };
    wm_alert_kind(WM_CAUTION, "Empty the Trash?", m, btn, 2, 1, empty_answer, NULL);
}

/* ---- Get Info ------------------------------------------------------------------------------------ */
typedef struct { char path[192]; lv_obj_t *ta; bool volume, applied; } info_t;
static void info_apply(info_t *in)
{
    if (in->volume || !in->ta || in->applied) return;
    const char *nn = lv_textarea_get_text(in->ta);
    if (strcmp(nn, base_name(in->path)) && do_rename(in->path, nn)) {
        char dir[192];
        parent_of(in->path, dir, sizeof dir);
        snprintf(in->path, sizeof in->path, "%s/%s", dir, nn);
        refresh_all();
    }
}
static void info_ready(lv_event_t *e) { info_apply(lv_event_get_user_data(e)); }
static void info_closed(wm_win_t *w) { info_t *in = wm_user(w); info_apply(in); in->applied = true; lv_free(in); }
static void info_row(lv_obj_t *g, const char *label, const char *value)
{
    lv_obj_t *slot = ui_labeled(g, label, 76);
    lv_obj_t *v = ui_label(slot, value, T5F_BODY, C_INK);
    lv_obj_set_style_max_width(v, PT(190), 0);
    lv_label_set_long_mode(v, LV_LABEL_LONG_MODE_WRAP);
}
static void info_open(const char *path, bool volume)
{
    info_t *in = lv_malloc_zeroed(sizeof *in);
    snprintf(in->path, sizeof in->path, "%s", path);
    in->volume = volume;
    entry_t en;
    memset(&en, 0, sizeof en);
    snprintf(en.name, sizeof en.name, "%s", base_name(path));
    char r[220];
    real(path, r, sizeof r);
    struct stat st;
    if (stat(r, &st) == 0) { en.dir = S_ISDIR(st.st_mode); en.size = st.st_size; en.mtime = st.st_mtime; }
    const plat_volume_t *vols;
    int nv = plat_volumes(&vols);
    const char *icon = icon_of(&en), *label = en.name;
    for (int i = 0; volume && i < nv; i++) if (!strcmp(vols[i].path, path)) { icon = vols[i].icon; label = vols[i].label; }
    char t[96];
    snprintf(t, sizeof t, "%s Info", label);
    wm_win_cfg_t wc = { .title = t, .x = -1, .w = 320, .h = 230, .app_name = "Files", .on_close = info_closed, .user = in };
    wm_win_t *w = wm_window(&wc);
    lv_obj_t *b = wm_content(w);
    ui_flex(b, LV_FLEX_FLOW_COLUMN, 8, 10);
    lv_obj_t *top = lv_obj_create(b);
    lv_obj_remove_style_all(top);
    lv_obj_set_size(top, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(top, LV_FLEX_FLOW_ROW, 10, 0);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    wm_icon(top, icon, 32);
    if (volume) ui_label(top, label, T5F_UI, C_INK);
    else {
        in->ta = ui_field(top, en.name, 230);
        lv_obj_add_event_cb(in->ta, info_ready, LV_EVENT_READY, in);
        lv_group_t *g = lv_group_get_default();
        if (g) { lv_group_add_obj(g, in->ta); lv_group_focus_obj(in->ta); }
        lv_obj_add_state(in->ta, LV_STATE_FOCUSED);
        lv_textarea_set_cursor_pos(in->ta, LV_TEXTAREA_CURSOR_LAST);
    }
    lv_obj_t *g = ui_group(b, "General Information", false);
    char v1[48], v2[48], dir[192];
    if (volume) {
        uint64_t tot = 0, fr = 0;
        plat_volume_space(path, &tot, &fr);
        info_row(g, "Kind:", strcmp(path, "/sd") ? "internal storage" : "removable card");
        fmt_size(v1, sizeof v1, (long long)tot, false); info_row(g, "Capacity:", v1);
        fmt_size(v2, sizeof v2, (long long)fr, false); info_row(g, "Available:", v2);
    } else {
        info_row(g, "Kind:", kind_of(&en));
        fmt_size(v1, sizeof v1, en.size, en.dir); info_row(g, "Size:", v1);
        parent_of(path, dir, sizeof dir); info_row(g, "Where:", dir);
        fmt_date(v2, sizeof v2, en.mtime); info_row(g, "Modified:", v2);
    }
}
static void act_info(void *a) { fwin_t *f = a; if (f->sel >= 0) info_open(f->e[f->sel].path, false); }

/* ---- windows --------------------------------------------------------------------------------------- */
static void on_key(wm_win_t *w, uint32_t key, uint8_t mods)
{
    (void)mods;
    fwin_t *f = wm_user(w);
    switch (key) {
    case 'n': case 'N': act_new_folder(f); break;
    case 'o': case 'O': act_open(f); break;
    case 'i': case 'I': act_info(f); break;
    case 'd': case 'D': act_duplicate(f); break;
    case 'r': case 'R': rename_begin(f); break;
    case 'c': case 'C': act_copy(f); break;
    case 'x': case 'X': act_cut(f); break;
    case 'v': case 'V': act_paste(f); break;
    case LV_KEY_BACKSPACE: act_trash(f); break;
    case LV_KEY_UP: if (f->sel > 0) select_i(f, f->sel - 1); else if (f->sel < 0 && f->n) select_i(f, 0); break;
    case LV_KEY_DOWN: if (f->sel + 1 < f->n) select_i(f, f->sel + 1); break;
    case LV_KEY_ENTER: act_open(f); break;
    }
}
static void on_resize(wm_win_t *w, int cw, int ch)
{
    (void)cw; (void)ch;
    fwin_t *f = wm_user(w);
    if (f && f->win && f->body && f->view == V_LIST) refresh(f);
}
static void on_closed(wm_win_t *w)
{
    fwin_t *f = wm_user(w);
    if (f->rename_ta) { lv_obj_delete(f->rename_ta); f->rename_ta = NULL; }
    for (int i = 0; i < MAXW; i++) if (s_open[i] == f) s_open[i] = NULL;
    lv_free(f->e);
    lv_free(f);
}

static void files_open_path(const char *path)
{
    for (int i = 0; i < MAXW; i++)
        if (s_open[i] && !strcmp(s_open[i]->path, path)) { wm_focus(s_open[i]->win); refresh(s_open[i]); return; }
    int slot = -1;
    for (int i = 0; i < MAXW; i++) if (!s_open[i]) { slot = i; break; }
    if (slot < 0) { oops("Too many folders are open.", "Close a Files window and try again."); return; }
    bool trash = !strcmp(path, TRASH);
    if (!trash && !exists(path)) {
        char m[160];
        snprintf(m, sizeof m, "\"%s\" isn't there. If it's on the microSD card, check that the card is in.", path);
        oops("That folder can't be found.", m);
        return;
    }
    fwin_t *f = lv_malloc_zeroed(sizeof *f);
    f->e = lv_malloc(sizeof(entry_t) * MAXE);
    snprintf(f->path, sizeof f->path, "%s", path);
    f->sel = f->tap_i = -1;
    f->view = V_LIST;
    wm_item_t file[] = { { "New Folder", "Ctrl N", act_new_folder, f }, { "Open", "Ctrl O", act_open, f }, { NULL },
                         { "Get Info...", "Ctrl I", act_info, f }, { "Duplicate", "Ctrl D", act_duplicate, f },
                         { "Rename", "Ctrl R", act_rename, f }, { NULL }, { "Move to Trash", "Ctrl \xe2\x86\x90", act_trash, f },
                         { NULL }, { "Close Window", "Ctrl W", act_close, f } };
    wm_item_t edit[] = { { "Cut", "Ctrl X", act_cut, f }, { "Copy", "Ctrl C", act_copy, f }, { "Paste", "Ctrl V", act_paste, f },
                         { NULL }, { "Rename", "Ctrl R", act_rename, f } };
    wm_item_t view[] = { { "as Icons", NULL, act_icons, f }, { "as List", NULL, act_list, f }, { NULL },
                         { "by Name", NULL, act_sort_name, f }, { "by Date", NULL, act_sort_date, f },
                         { "by Size", NULL, act_sort_size, f }, { "by Kind", NULL, act_sort_kind, f } };
    wm_item_t special[] = { { "Empty Trash...", NULL, act_empty_trash, f } };
    memcpy(f->file, file, sizeof file);
    memcpy(f->edit, edit, sizeof edit);
    memcpy(f->view_items, view, sizeof view);
    memcpy(f->special, special, sizeof special);
    f->menus[0] = (wm_menu_t){ "File", f->file, 10 };
    f->menus[1] = (wm_menu_t){ "Edit", f->edit, 5 };
    f->menus[2] = (wm_menu_t){ "View", f->view_items, 7 };
    f->menus[3] = (wm_menu_t){ "Special", f->special, 1 };
    const plat_volume_t *vols;
    int nv = plat_volumes(&vols);
    const char *title = trash ? "Trash" : base_name(path);
    for (int i = 0; i < nv; i++) if (!strcmp(vols[i].path, path)) title = vols[i].label;
    wm_win_cfg_t wc = { .title = title, .x = -1, .w = 440, .h = 250, .resizable = true, .info = "...", .app_name = "Files",
                        .min_w = 220, .min_h = 120, .menus = f->menus, .menu_count = 4, .on_close = on_closed,
                        .on_key = on_key, .on_resize = on_resize, .user = f };
    s_open[slot] = f;
    f->win = wm_window(&wc);
    f->body = wm_content(f->win);
    lv_obj_set_layout(f->body, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(f->body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_border_color(f->body, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(f->body, ui_hair(), 0);
    refresh(f);
}

static void files_open(const char *arg)
{
    if (!arg) { files_open_path("/sd"); return; }
    if (!strcmp(arg, "trash:empty")) { act_empty_trash(NULL); return; }
    if (!strncmp(arg, "info:", 5)) { info_open(arg + 5, true); return; }
    files_open_path(arg);
}

static const app_t FILES = { "files", "Files", "files", files_open, true };
void app_files_register(void) { app_register(&FILES); }
