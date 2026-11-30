// Lua Console (type Lua, see results) and Script Editor (edit, check and run .lua files, with
// Run, Stop and Check Syntax in a toolbar and the script's output below the text).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "t5desk/app.h"
#include "t5desk/lrt.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

/* An output pane: lines of small text in a Platinum scroll view, newest at the bottom. */
typedef struct { lv_obj_t *view; int lines; } log_t;
static void log_add(log_t *lg, const char *text, uint32_t color)
{
    if (!lg->view) return;
    if (lg->lines >= 200) { lv_obj_delete(lv_obj_get_child(lg->view, 0)); lg->lines--; }
    lv_obj_t *l = ui_label(lg->view, text, T5F_META, color);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lg->lines++;
    lv_obj_update_layout(lg->view);
    lv_obj_scroll_to_y(lg->view, LV_COORD_MAX, LV_ANIM_OFF);
}
static lv_obj_t *log_make(lv_obj_t *parent, log_t *lg)
{
    lv_obj_t *wrap = lv_obj_create(parent);
    lv_obj_remove_style_all(wrap);
    lv_obj_set_width(wrap, LV_PCT(100));
    lv_obj_remove_flag(wrap, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_border_color(wrap, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(wrap, ui_hair(), 0);
    lg->view = ui_scrollview(wrap, false);
    lv_obj_set_style_bg_color(lg->view, lv_color_hex(C_HI), 0);
    lv_obj_set_style_bg_opa(lg->view, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(lg->view, PT(4), 0);
    lv_obj_set_layout(lg->view, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(lg->view, LV_FLEX_FLOW_COLUMN);
    lg->lines = 0;
    return wrap;
}

/* ---- Lua Console ------------------------------------------------------------------------- */
static struct { wm_win_t *w; lapp_t *app; log_t log; lv_obj_t *field; } K;
static void con_print(void *ctx, const char *text) { (void)ctx; log_add(&K.log, text, C_INK); }
static void con_ended(void *ctx, const char *err)
{
    (void)ctx;
    K.app = NULL;
    if (K.w) log_add(&K.log, err ? err : "The console's Lua stopped. Close and reopen the window to start again.", C_DOWN);
}
static void con_enter(lv_event_t *e)
{
    (void)e;
    const char *code = lv_textarea_get_text(K.field);
    if (!*code) return;
    char echo[300];
    snprintf(echo, sizeof echo, "> %s", code);
    log_add(&K.log, echo, C_SEL);
    if (K.app) lrt_eval(K.app, code);
    lv_textarea_set_text(K.field, "");
}
static void con_closed(wm_win_t *w)
{
    (void)w;
    if (K.app) lrt_detach(K.app);
    memset(&K, 0, sizeof K);
}
static void con_resize(wm_win_t *w, int cw, int ch)
{
    (void)w; (void)cw;
    if (K.log.view) lv_obj_set_height(lv_obj_get_parent(lv_obj_get_parent(K.log.view)), PT(LV_MAX(40, ch - 48)));
}
static void console_open(const char *arg)
{
    (void)arg;
    if (K.w) { wm_focus(K.w); return; }
    wm_win_cfg_t c = { .title = "Lua Console", .x = -1, .w = 460, .h = 280, .resizable = true, .min_w = 260, .min_h = 140,
                       .app_name = "Lua Console", .on_close = con_closed, .on_resize = con_resize };
    K.w = wm_window(&c);
    lv_obj_t *b = wm_content(K.w);
    ui_flex(b, LV_FLEX_FLOW_COLUMN, 6, 6);
    lv_obj_t *lw = log_make(b, &K.log);
    int cw, ch;
    wm_content_size(K.w, &cw, &ch);
    lv_obj_set_height(lw, PT(ch - 48));
    lv_obj_t *row = lv_obj_create(b);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(row, LV_FLEX_FLOW_ROW, 6, 0);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    ui_label(row, ">", T5F_UI, C_INK);
    K.field = ui_field(row, "", cw - 30);
    lv_obj_add_event_cb(K.field, con_enter, LV_EVENT_READY, NULL);
    lv_group_t *g = lv_group_get_default();
    if (g) { lv_group_add_obj(g, K.field); lv_group_focus_obj(K.field); }
    lv_obj_add_state(K.field, LV_STATE_FOCUSED);
    log_add(&K.log, "Lua 5.4 \xc2\xb7 ui, sensors, gpio, i2c, fs, timer and app are ready. Try: sensors.read(\"bmp390.temp\")", C_INK2);
    lrt_cfg_t cfg = { .name = "Lua Console", .dir = "/data", .source = "", .chunkname = "console", .perms = LP_ALL, .console = true,
                      .keep_going = true, .print = con_print, .ended = con_ended };
    K.app = lrt_start(&cfg);
    if (!K.app) log_add(&K.log, "Lua couldn't start: not enough memory.", C_DOWN);
}
static const app_t CONSOLE = { "console", "Lua Console", "console", console_open, true };

/* ---- Script Editor ------------------------------------------------------------------------- */
typedef struct {
    wm_win_t *w;
    lv_obj_t *ta, *run, *stop, *status;
    log_t log;
    lapp_t *app;
    char path[192];
    wm_item_t file[6];
    wm_menu_t menus[1];
} ed_t;

static void ed_title(ed_t *e)
{
    const char *base = strrchr(e->path, '/');
    char t[96];
    snprintf(t, sizeof t, "%s", e->path[0] ? (base ? base + 1 : e->path) : "untitled.lua");
    wm_set_title(e->w, t);
}
static void ed_buttons(ed_t *e)
{
    if (e->app) { lv_obj_add_state(e->run, LV_STATE_DISABLED); lv_obj_remove_state(e->stop, LV_STATE_DISABLED); }
    else { lv_obj_remove_state(e->run, LV_STATE_DISABLED); lv_obj_add_state(e->stop, LV_STATE_DISABLED); }
    lv_obj_invalidate(e->run);
    lv_obj_invalidate(e->stop);
}
static void ed_print(void *ctx, const char *text) { log_add(&((ed_t *)ctx)->log, text, C_INK); }
static void ed_ended(void *ctx, const char *err)
{
    ed_t *e = ctx;
    e->app = NULL;
    log_add(&e->log, err ? err : "Finished.", err ? C_DOWN : C_INK2);
    lv_label_set_text(e->status, err ? "Stopped with an error." : "Not running.");
    ed_buttons(e);
}
static bool ed_save_to(ed_t *e)
{
    if (!e->path[0]) {
        char real[220];
        plat_path("/data/scripts", real, sizeof real);
        plat_mkdir(real);
        for (int k = 1; k < 100; k++) {
            snprintf(e->path, sizeof e->path, "/data/scripts/script %d.lua", k);
            plat_path(e->path, real, sizeof real);
            FILE *t = fopen(real, "r");
            if (!t) break;
            fclose(t);
        }
        ed_title(e);
    }
    char real[220];
    plat_path(e->path, real, sizeof real);
    FILE *f = fopen(real, "wb");
    if (!f) { log_add(&e->log, "Couldn't save: the disk may be full, or the card was removed.", C_DOWN); return false; }
    fputs(lv_textarea_get_text(e->ta), f);
    fclose(f);
    return true;
}
static void ed_save(void *a) { ed_t *e = a; if (ed_save_to(e)) { log_add(&e->log, "Saved.", C_INK2); plat_sound("click"); } }
static void ed_check(lv_event_t *ev)
{
    ed_t *e = lv_event_get_user_data(ev);
    char err[200];
    const char *base = e->path[0] ? strrchr(e->path, '/') + 1 : "untitled.lua";
    if (lrt_check(lv_textarea_get_text(e->ta), base, err, sizeof err)) log_add(&e->log, "The syntax is fine.", C_OK);
    else log_add(&e->log, err, C_DOWN);
}
static void ed_run_do(ed_t *e);
static void ed_run(lv_event_t *ev) { ed_run_do(lv_event_get_user_data(ev)); }
static void ed_run_do(ed_t *e)
{
    if (e->app) return;
    char err[200];
    const char *base = e->path[0] ? strrchr(e->path, '/') + 1 : "untitled.lua";
    if (!lrt_check(lv_textarea_get_text(e->ta), base, err, sizeof err)) { log_add(&e->log, err, C_DOWN); return; }
    if (e->path[0]) ed_save_to(e);
    char dir[192] = "/data/scripts";
    lpkg_t pkg;
    uint32_t perms = LP_ALL;                   /* a loose script: the editor is a developer tool */
    const char *name = base;
    if (e->path[0]) {
        snprintf(dir, sizeof dir, "%s", e->path);
        char *s = strrchr(dir, '/');
        if (s) *s = 0;
        if (lrt_read_manifest(dir, &pkg)) { perms = pkg.perms; name = pkg.name; }   /* inside a package: its permissions */
    }
    lrt_cfg_t c = { .name = name, .dir = dir, .source = lv_textarea_get_text(e->ta), .chunkname = base, .perms = perms,
                    .print = ed_print, .ended = ed_ended, .ctx = e };
    e->app = lrt_start(&c);
    if (!e->app) { log_add(&e->log, "Lua couldn't start: not enough memory.", C_DOWN); return; }
    log_add(&e->log, "Running...", C_INK2);
    lv_label_set_text(e->status, "Running.");
    ed_buttons(e);
}
static void ed_stop(lv_event_t *ev) { ed_t *e = lv_event_get_user_data(ev); if (e->app) lrt_stop(e->app); }
static void ed_close(void *a) { wm_close(((ed_t *)a)->w); }
static void ed_new(void *a) { (void)a; app_open("editor", NULL); }
static const char *const LUA_EXTS[] = { "lua", NULL };
static void ed_chosen(const char *path, void *arg) { (void)arg; app_open("editor", path); }
static void ed_open_dlg(void *a) { (void)a; ui_open_dialog("Open a Script", "Script Editor", "/data/apps", LUA_EXTS, ed_chosen, NULL); }
static void ed_key(wm_win_t *w, uint32_t key, uint8_t mods)
{
    (void)mods;
    ed_t *e = wm_user(w);
    if (key == 's' || key == 'S') ed_save(e);
    else if (key == 'r' || key == 'R') ed_run_do(e);
    else if (key == 'o' || key == 'O') ed_open_dlg(e);
}
static void ed_closed(wm_win_t *w)
{
    ed_t *e = wm_user(w);
    if (e->app) lrt_detach(e->app);
    free(e);
}
static void ed_resize(wm_win_t *w, int cw, int ch)
{
    (void)cw;
    ed_t *e = wm_user(w);
    if (!e || !e->ta) return;
    int log_h = LV_MAX(50, ch / 4);
    lv_obj_set_height(e->ta, PT(LV_MAX(40, ch - log_h - 46)));
    lv_obj_set_height(lv_obj_get_parent(lv_obj_get_parent(e->log.view)), PT(log_h));
}
static void editor_open(const char *arg)
{
    ed_t *e = calloc(1, sizeof *e);
    if (!e) return;
    if (arg && *arg == '/') snprintf(e->path, sizeof e->path, "%s", arg);
    e->file[0] = (wm_item_t){ .label = "New Script", .shortcut = "Ctrl N", .fn = ed_new, .arg = e };
    e->file[1] = (wm_item_t){ .label = "Open...", .shortcut = "Ctrl O", .fn = ed_open_dlg, .arg = e };
    e->file[2] = (wm_item_t){ .label = "Save", .shortcut = "Ctrl S", .fn = ed_save, .arg = e };
    e->file[3] = (wm_item_t){ 0 };
    e->file[4] = (wm_item_t){ .label = "Close Window", .shortcut = "Ctrl W", .fn = ed_close, .arg = e };
    e->menus[0] = (wm_menu_t){ "File", e->file, 5 };
    wm_win_cfg_t c = { .title = "Script Editor", .x = -1, .w = 480, .h = 310, .resizable = true, .min_w = 300, .min_h = 180,
                       .app_name = "Script Editor", .menus = e->menus, .menu_count = 1, .on_key = ed_key,
                       .on_close = ed_closed, .on_resize = ed_resize, .user = e };
    e->w = wm_window(&c);
    lv_obj_t *b = wm_content(e->w);
    ui_flex(b, LV_FLEX_FLOW_COLUMN, 6, 6);
    lv_obj_t *bar = lv_obj_create(b);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(bar, LV_FLEX_FLOW_ROW, 10, 0);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    ui_button(bar, "Check Syntax", false, ed_check, e);
    e->stop = ui_button(bar, "Stop", false, ed_stop, e);
    e->run = ui_button(bar, "Run", true, ed_run, e);
    e->status = ui_label(bar, "Not running.", T5F_BODY, C_INK2);
    e->ta = lv_textarea_create(b);
    lv_obj_set_width(e->ta, LV_PCT(100));
    lv_obj_set_style_text_font(e->ta, ui_font(T5F_META), 0);
    lv_obj_set_style_text_color(e->ta, lv_color_hex(C_INK), 0);
    lv_obj_set_style_bg_color(e->ta, lv_color_hex(C_HI), 0);
    lv_obj_set_style_bg_opa(e->ta, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(e->ta, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(e->ta, ui_hair(), 0);
    lv_obj_set_style_radius(e->ta, 0, 0);
    lv_obj_set_style_pad_all(e->ta, PT(4), 0);
    lv_obj_set_style_bg_color(e->ta, lv_color_hex(C_INK), LV_PART_CURSOR);
    lv_obj_set_style_bg_opa(e->ta, LV_OPA_COVER, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_width(e->ta, LV_MAX(1, PT(1)), LV_PART_CURSOR);
    lv_obj_set_style_bg_color(e->ta, lv_color_hex(0xccccff), LV_PART_SELECTED);
    ui_scrollbar_style(e->ta);
    log_make(b, &e->log);
    if (e->path[0]) {
        char real[220];
        plat_path(e->path, real, sizeof real);
        FILE *f = fopen(real, "rb");
        if (f) {
            char *buf = plat_realloc(NULL, 32768);          /* PSRAM, not internal RAM */
            if (buf) {
                size_t n = fread(buf, 1, 32767, f);
                buf[n] = 0;
                lv_textarea_set_text(e->ta, buf);
                lv_textarea_set_cursor_pos(e->ta, 0);
                plat_realloc(buf, 0);
            }
            fclose(f);
        } else log_add(&e->log, "That file couldn't be read.", C_DOWN);
    } else lv_textarea_set_text(e->ta, "-- A new script. Run shows its output below.\nprint(\"Hello from Lua\")\n");
    lv_group_t *g = lv_group_get_default();
    if (g) { lv_group_add_obj(g, e->ta); lv_group_focus_obj(e->ta); }
    lv_obj_add_state(e->ta, LV_STATE_FOCUSED);
    ed_title(e);
    ed_buttons(e);
    int cw, ch;
    wm_content_size(e->w, &cw, &ch);
    ed_resize(e->w, cw, ch);
}
static const app_t EDITOR = { "editor", "Script Editor", "editor", editor_open, true };

/* ---- Lua apps in the system menu ----------------------------------------------------------- */
static PSRAM_BSS lpkg_t s_pkgs[16];
static PSRAM_BSS wm_item_t s_pkg_items[17];
static wm_menu_t s_pkg_menu = { "Lua Apps", s_pkg_items, 0 };
static void launch(void *arg) { lrt_launch(arg); }
const wm_menu_t *lua_apps_menu(void)
{
    int all = lrt_packages(s_pkgs, 16), n = 0;
    for (int i = 0; i < all; i++) if (!s_pkgs[i].elf[0]) s_pkgs[n++] = s_pkgs[i];   /* native apps are under Applications */
    for (int i = 0; i < n; i++) s_pkg_items[i] = (wm_item_t){ .label = s_pkgs[i].name, .fn = launch, .arg = s_pkgs[i].dir, .icon = s_pkgs[i].icon };
    if (!n) s_pkg_items[n++] = (wm_item_t){ .label = "No Lua apps yet", .disabled = true };
    s_pkg_menu.count = n;
    return &s_pkg_menu;
}

void app_luatools_register(void)
{
    app_register(&CONSOLE);
    app_register(&EDITOR);
}
