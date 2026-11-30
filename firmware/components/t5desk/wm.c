// Window manager: desktop, windows, pop-up windows (tabs along the bottom), alerts, the
// control strip, desktop icons, wallpaper, touch lock and shortcuts. Menus live in menu.c.
// Portable (LVGL + plat.h).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "t5desk/app.h"
#include "t5desk/plat.h"
#include "t5desk/rec.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"
#include "t5desk/picio.h"
#include "wm_priv.h"
/* object internals, for wm_app_memory */
#include "src/core/lv_obj_private.h"
#include "src/core/lv_obj_class_private.h"
#include "src/core/lv_obj_style_private.h"
#include "src/misc/lv_style_private.h"
#include "src/widgets/label/lv_label_private.h"
void lv_image_cache_drop(const void *src);   /* LVGL, not in lvgl.h */

#define MAX_ICONS 24
#define TAB_PT    STRIP_PT
#define C_PRESS_BG 0x8c8c8c

lv_obj_t *s_desk, *s_winlayer;
wm_win_t *s_wins;
static lv_obj_t *s_obar[4], *s_tablayer;   /* the drag outline: four edge bars, so a move redraws only edges */
static lv_obj_t *s_strip, *s_strip_mods, *s_strip_rec_dot, *s_strip_handle;
static lv_obj_t *s_alert_blocker, *s_lock_blocker, *s_lock_toast;
static int s_cascade;
static bool s_locked, s_strip_open = true;
static int s_volume = 60;

typedef struct { const char *label, *icon; void (*open)(void *); void *arg; void (*context)(void *, int, int); bool alias; } dicon_t;   /* alias: an app's icon, arg its id */
static dicon_t s_icons[MAX_ICONS];
static int s_icons_n;

static wm_alert_cb_t s_alert_cb;
static void *s_alert_arg;
static int s_alert_default, s_alert_cancel;

static void tabs_layout(void);

/* ---- helpers ---------------------------------------------------------------------------- */
lv_obj_t *wm__plain(lv_obj_t *parent, int x, int y, int w, int h, uint32_t bg)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);    /* opt in where a part should take touches */
    return o;
}
#define plain_px wm__plain

/* Pinstripe tile, highlight, shadow, face rows over 256 x 30 px: a tiled background is drawn one tile
 * at a time, so a 1 x 3 tile made a title bar thousands of image draws. Built in desktop_build. */
#define STRIPE_W 256
#define STRIPE_H 30
static lv_draw_buf_t *s_stripe;
static uint16_t rgb565(uint32_t c) { return ((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x001F); }

wm_win_t *wm__win_of(lv_obj_t *o)
{
    while (o && lv_obj_get_parent(o) != s_winlayer) o = lv_obj_get_parent(o);
    if (!o) return NULL;
    for (wm_win_t *w = s_wins; w; w = w->next) if (w->obj == o) return w;
    return NULL;
}
#define win_of wm__win_of

bool wm__visible(wm_win_t *w) { return w && !w->closing && !w->hidden && !(w->popup && !w->popped); }
bool wm_showing(wm_win_t *w) { return wm__visible(w) && !w->collapsed; }

static void win_apply_visibility(wm_win_t *w)
{
    if (wm__visible(w)) lv_obj_remove_flag(w->obj, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(w->obj, LV_OBJ_FLAG_HIDDEN);
    if (w->tab) { if (w->hidden || w->closing) lv_obj_add_flag(w->tab, LV_OBJ_FLAG_HIDDEN); else lv_obj_remove_flag(w->tab, LV_OBJ_FLAG_HIDDEN); }
}

/* ---- title-bar boxes -------------------------------------------------------------------- */
enum { BOX_CLOSE, BOX_ZOOM, BOX_COLLAPSE };
static void box_draw(lv_event_t *e)
{
    lv_obj_t *b = lv_event_get_target_obj(e);
    int kind = (int)(intptr_t)lv_event_get_user_data(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(b, &a);
    int t = ui_hair(), l = ui_line();
    bool pressed = lv_obj_has_state(b, LV_STATE_PRESSED);
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_TRANSP;
    d.border_color = lv_color_hex(C_INK);
    d.border_width = l;
    d.border_opa = LV_OPA_COVER;
    lv_draw_rect(layer, &d, &a);
    lv_area_t in = { a.x1 + l + t, a.y1 + l + t, a.x2 - l - t, a.y2 - l - t };
    d.border_width = 0;
    d.bg_opa = LV_OPA_COVER;
    d.bg_color = lv_color_hex(pressed ? C_SH : C_BOX);
    lv_draw_rect(layer, &d, &in);
    if (!pressed) {
        d.bg_color = lv_color_hex(C_HI);
        lv_area_t h1 = { in.x1, in.y1, in.x2, in.y1 + t - 1 }, h2 = { in.x1, in.y1, in.x1 + t - 1, in.y2 };
        lv_draw_rect(layer, &d, &h1);
        lv_draw_rect(layer, &d, &h2);
        d.bg_color = lv_color_hex(C_SH);              /* and the dark edge: a raised Platinum box */
        lv_area_t s1 = { in.x1 + t, in.y2 - t + 1, in.x2, in.y2 }, s2 = { in.x2 - t + 1, in.y1 + t, in.x2, in.y2 };
        lv_draw_rect(layer, &d, &s1);
        lv_draw_rect(layer, &d, &s2);
    }
    d.bg_color = lv_color_hex(C_INK);
    if (kind == BOX_ZOOM) {
        int z = (in.x2 - in.x1) / 2 + 1;
        lv_area_t zr = { in.x1, in.y1, in.x1 + z, in.y1 + z };
        d.bg_opa = LV_OPA_TRANSP;
        d.border_width = l;
        d.border_color = lv_color_hex(C_INK);
        lv_draw_rect(layer, &d, &zr);
    } else if (kind == BOX_COLLAPSE) {
        int cy = (in.y1 + in.y2) / 2;
        lv_area_t r1 = { in.x1, cy - l - t, in.x2, cy - t - 1 }, r2 = { in.x1, cy + t, in.x2, cy + t + l - 1 };
        lv_draw_rect(layer, &d, &r1);
        lv_draw_rect(layer, &d, &r2);
    }
}

static void box_press(lv_event_t *e) { (void)e; plat_sound("press"); }

static lv_obj_t *box_make(lv_obj_t *tb, int kind, lv_event_cb_t cb, wm_win_t *w)
{
    lv_obj_t *b = lv_obj_create(tb);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, PT(BOX_PT), PT(BOX_PT));
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_ext_click_area(b, PT(10));         /* about a 35 pt hit square: finger-sized, drawn OS 9 size */
    lv_obj_add_event_cb(b, box_draw, LV_EVENT_DRAW_MAIN, (void *)(intptr_t)kind);
    lv_obj_add_event_cb(b, box_press, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, w);
    return b;
}

static void grow_draw(lv_event_t *e)
{
    lv_obj_t *g = lv_event_get_target_obj(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(g, &a);
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.width = ui_hair();
    int s = a.x2 - a.x1;
    for (int k = 1; k <= 3; k++) {
        int o = s * k / 4;
        d.color = lv_color_hex(C_SH);
        d.p1 = (lv_point_precise_t){ a.x2 - o, a.y2 };
        d.p2 = (lv_point_precise_t){ a.x2, a.y2 - o };
        lv_draw_line(layer, &d);
        d.color = lv_color_hex(C_HI);
        d.p1 = (lv_point_precise_t){ a.x2 - o + ui_hair(), a.y2 };
        d.p2 = (lv_point_precise_t){ a.x2, a.y2 - o + ui_hair() };
        lv_draw_line(layer, &d);
    }
}

/* ---- layout ------------------------------------------------------------------------------ */
static void geometry_px(wm_win_t *w, int *x, int *y, int *ww, int *hh)
{
    if (w->zoomed) {
        *x = 0; *y = PT(MENU_PT);
        *ww = PT(ui_screen_w());
        *hh = PT(ui_screen_h() - MENU_PT - STRIP_PT);   /* stops above the control strip */
    } else if (w->popup) {
        /* a pop-up window rises from its tab at the bottom of the screen */
        int sw = ui_screen_w(), sh = ui_screen_h(), h = LV_MIN(w->h, sh - MENU_PT - TAB_PT - 4);
        *ww = PT(w->w);
        *x = PT(LV_CLAMP(0, w->tab_x - 12, sw - w->w));
        *hh = PT(h);
        *y = PT(sh - h);
    } else {
        *x = PT(w->x); *y = PT(w->y); *ww = PT(w->w); *hh = PT(w->h);
    }
}

static void win_layout(wm_win_t *w)
{
    int x, y, ww, hh;
    geometry_px(w, &x, &y, &ww, &hh);
    int l = ui_line(), inner = ww - 2 * l, tb = PT(TB_PT), info = w->info ? PT(INFO_PT) : 0;
    lv_obj_set_pos(w->obj, x, y);
    lv_obj_set_size(w->obj, ww, w->collapsed ? tb + 2 * l : hh);
    lv_obj_set_size(w->tb, inner, tb);
    int box = PT(BOX_PT), m = PT(4), by = (tb - box) / 2;
    lv_obj_set_pos(w->bclose, m, by);
    lv_obj_set_pos(w->bcoll, inner - m - box, by);
    lv_obj_set_pos(w->bzoom, inner - m - 2 * box - PT(5), by);
    lv_obj_set_width(w->title, LV_SIZE_CONTENT);
    lv_obj_update_layout(w->title);
    int tw = lv_obj_get_width(w->title), max_tw = inner - 2 * (m + 2 * box + PT(16));
    if (tw > max_tw) { lv_obj_set_width(w->title, max_tw); tw = max_tw; }
    int tx = (inner - tw) / 2;
    lv_obj_set_pos(w->title, tx, (tb - lv_obj_get_height(w->title)) / 2);
    int sl = m + box + PT(6), sr = tx + tw + PT(6), se = inner - m - 2 * box - PT(11);
    int sh = PT(10), sy = (tb - sh) / 2;
    lv_obj_set_pos(w->stripe_l, sl, sy);
    lv_obj_set_size(w->stripe_l, LV_MAX(0, tx - PT(6) - sl), sh);
    lv_obj_set_pos(w->stripe_r, sr, sy);
    lv_obj_set_size(w->stripe_r, LV_MAX(0, se - sr), sh);
    if (w->info) {
        lv_obj_set_pos(w->info, PT(FRAME_PT) - ui_hair(), tb);
        lv_obj_set_size(w->info, inner - 2 * PT(FRAME_PT) + 2 * ui_hair(), info);
    }
    int cw = inner - 2 * PT(FRAME_PT), ch = hh - 2 * l - tb - info - PT(FRAME_PT) - (w->info ? ui_hair() : 0);
    lv_obj_set_pos(w->content, PT(FRAME_PT), tb + info + (w->info ? ui_hair() : 0));
    lv_obj_set_size(w->content, cw, ch);
    if (w->collapsed) {
        lv_obj_add_flag(w->content, LV_OBJ_FLAG_HIDDEN);
        if (w->info) lv_obj_add_flag(w->info, LV_OBJ_FLAG_HIDDEN);
        if (w->grow) lv_obj_add_flag(w->grow, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(w->content, LV_OBJ_FLAG_HIDDEN);
        if (w->info) lv_obj_remove_flag(w->info, LV_OBJ_FLAG_HIDDEN);
        if (w->grow) {
            if (w->popup) lv_obj_add_flag(w->grow, LV_OBJ_FLAG_HIDDEN);
            else {
                lv_obj_remove_flag(w->grow, LV_OBJ_FLAG_HIDDEN);
                lv_obj_set_pos(w->grow, inner - PT(GROW_PT), hh - 2 * l - PT(GROW_PT));
            }
        }
    }
    if (w->cfg.on_resize && !w->collapsed) w->cfg.on_resize(w, PX2PT(cw), PX2PT(ch));
}

void wm_set_tb_color(wm_win_t *w, uint32_t rgb)
{
    if (!w || !w->cfg.tb_color) return;
    w->cfg.tb_color = rgb;
    lv_obj_set_style_bg_color(w->tb, lv_color_hex(rgb), 0);
    lv_obj_set_style_bg_color(w->obj, lv_color_hex(rgb), 0);
}
static void win_set_active_look(wm_win_t *w, bool active)
{
    lv_obj_set_style_text_color(w->title, lv_color_hex(active ? C_INK : C_DIM), 0);
}

/* ---- focus -------------------------------------------------------------------------------- */
wm_win_t *wm_active(void)
{
    int n = lv_obj_get_child_count(s_winlayer);
    for (int i = n - 1; i >= 0; i--) {
        wm_win_t *w = win_of(lv_obj_get_child(s_winlayer, i));
        if (wm__visible(w)) return w;
    }
    return NULL;
}

void wm_focus(wm_win_t *w)
{
    if (!w || w->closing) return;
    wm_win_t *was = wm_active();
    if (w->hidden) wm__show_app(w->cfg.app_name, true);
    lv_obj_move_foreground(w->obj);
    for (wm_win_t *o = s_wins; o; o = o->next) win_set_active_look(o, o == w);
    if (was != w) wm__menubar_refresh();
    if (was != w && w->cfg.on_focus) w->cfg.on_focus(w);
}

static void focus_top(void)
{
    wm_win_t *a = wm_active();
    for (wm_win_t *o = s_wins; o; o = o->next) win_set_active_look(o, o == a);
    wm__menubar_refresh();
}

void wm__show_app(const char *app, bool show)
{
    for (wm_win_t *w = s_wins; w; w = w->next) {
        if (w->closing) continue;
        bool mine = app && w->cfg.app_name && !strcmp(w->cfg.app_name, app);
        if (!mine) continue;
        w->hidden = !show;
        win_apply_visibility(w);
    }
    focus_top();
}

/* Any press inside a window brings it forward (indev-level, so contents needn't bubble). */
static void indev_pressed(lv_event_t *e)
{
    (void)e;
    lv_obj_t *o = lv_indev_get_active_obj();
    wm__balloon_check(o);
    wm_win_t *w = win_of(o);
    if (w) wm_focus(w);
}

/* ---- dragging, resizing, double-tap ------------------------------------------------------- */
static lv_point_t s_grab, s_start;
static int s_ox, s_oy, s_ow, s_oh;
static wm_win_t *s_tap_w;
static uint32_t s_tap_ms;

/* The outline is four thin bars rather than one hollow box: LVGL redraws an object's whole
 * bounding box when it moves, so a hollow box made every step of a drag repaint the window's
 * full area (and everything under it) twice. Bars repaint only the strips they cross. */
static int s_ol_x, s_ol_y, s_ol_w, s_ol_h;
static bool s_ol_on;
static void outline_show(int x, int y, int w, int h)
{
    if (!s_ol_on) plat_sound("drag");
    int t = ui_line();
    const int r[4][4] = { { x, y, w, t }, { x, y + h - t, w, t }, { x, y, t, h }, { x + w - t, y, t, h } };
    for (int i = 0; i < 4; i++) {
        lv_obj_set_pos(s_obar[i], r[i][0], r[i][1]);
        lv_obj_set_size(s_obar[i], r[i][2], r[i][3]);
        if (!s_ol_on) lv_obj_remove_flag(s_obar[i], LV_OBJ_FLAG_HIDDEN);
    }
    /* Reordering invalidates the whole parent (the top layer, so the full screen): only when
     * something was added above the bars since. */
    int n = (int)lv_obj_get_child_count(lv_layer_top());
    bool on_top = true;
    for (int i = 0; i < 4; i++) on_top = on_top && lv_obj_get_index(s_obar[i]) >= n - 4;
    if (!s_ol_on && !on_top)
        for (int i = 0; i < 4; i++) lv_obj_move_foreground(s_obar[i]);
    s_ol_x = x; s_ol_y = y; s_ol_w = w; s_ol_h = h;
    s_ol_on = true;
}
static void outline_hide(void)
{
    for (int i = 0; i < 4; i++) lv_obj_add_flag(s_obar[i], LV_OBJ_FLAG_HIDDEN);
    s_ol_on = false;
}

static void on_title(lv_event_t *e)
{
    wm_win_t *w = lv_event_get_user_data(e);
    lv_event_code_t c = lv_event_get_code(e);
    lv_indev_t *in = lv_indev_active();
    if (!in) return;
    lv_point_t p;
    lv_indev_get_point(in, &p);
    if (c == LV_EVENT_PRESSED) {
        wm_focus(w);
        s_start = p;
        s_ox = lv_obj_get_x(w->obj); s_oy = lv_obj_get_y(w->obj);
        s_grab.x = p.x - s_ox; s_grab.y = p.y - s_oy;
    } else if (c == LV_EVENT_PRESSING) {
        int dx = p.x - s_start.x, dy = p.y - s_start.y;
        if (!s_ol_on && dx * dx + dy * dy < PT(4) * PT(4)) return;
        if (w->zoomed) return;
        int ny = LV_MAX(PT(MENU_PT), p.y - s_grab.y);
        outline_show(p.x - s_grab.x, ny, lv_obj_get_width(w->obj), lv_obj_get_height(w->obj));
    } else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        if (s_ol_on) {
            outline_hide();
            plat_sound("drop");
            int nx = PX2PT(s_ol_x), ny = PX2PT(s_ol_y);
            /* dropping the title bar on the bottom edge turns it into a pop-up window */
            if (!w->popup && PX2PT(p.y) > ui_screen_h() - TAB_PT) {
                w->x = LV_CLAMP(0, nx, ui_screen_w() - w->w);
                wm__set_popup(w, true);
                s_tap_w = NULL;
                return;
            }
            if (w->popup) { wm__set_popup(w, false); }
            nx = LV_CLAMP(40 - w->w, nx, ui_screen_w() - 40);       /* keep 40 pt of title bar reachable */
            ny = LV_CLAMP(MENU_PT, ny, ui_screen_h() - TB_PT - TAB_PT);
            w->x = nx; w->y = ny;
            win_layout(w);
            s_tap_w = NULL;
            return;
        }
        if (c == LV_EVENT_RELEASED) {
            if (s_tap_w == w && lv_tick_elaps(s_tap_ms) < 400) { s_tap_w = NULL; if (plat_setting_get("dblcoll", 1)) wm_toggle_collapse(w); }
            else { s_tap_w = w; s_tap_ms = lv_tick_get(); }
        }
    }
}

static void on_grow(lv_event_t *e)
{
    wm_win_t *w = lv_event_get_user_data(e);
    lv_event_code_t c = lv_event_get_code(e);
    lv_indev_t *in = lv_indev_active();
    if (!in) return;
    lv_point_t p;
    lv_indev_get_point(in, &p);
    int minw = PT(w->cfg.min_w ? w->cfg.min_w : 160), minh = PT(w->cfg.min_h ? w->cfg.min_h : 80);
    if (c == LV_EVENT_PRESSED) {
        wm_focus(w);
        plat_sound("press");
        if (w->zoomed) { w->zoomed = false; win_layout(w); }
        s_start = p;
        s_ox = lv_obj_get_x(w->obj); s_oy = lv_obj_get_y(w->obj);
        s_ow = lv_obj_get_width(w->obj); s_oh = lv_obj_get_height(w->obj);
    } else if (c == LV_EVENT_PRESSING) {
        int nw = LV_MAX(minw, s_ow + p.x - s_start.x), nh = LV_MAX(minh, s_oh + p.y - s_start.y);
        outline_show(s_ox, s_oy, nw, nh);
    } else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        if (!s_ol_on) return;
        outline_hide();
        plat_sound("drop");
        w->w = PX2PT(s_ol_w);
        w->h = PX2PT(s_ol_h);
        win_layout(w);
    }
}

static void on_close_box(lv_event_t *e) { wm_close(lv_event_get_user_data(e)); }
static void on_zoom_box(lv_event_t *e) { wm_toggle_zoom(lv_event_get_user_data(e)); }
static void on_coll_box(lv_event_t *e) { wm_toggle_collapse(lv_event_get_user_data(e)); }

/* ---- pop-up windows: a tab along the bottom of the screen ---------------------------------- */
static void tab_draw(lv_event_t *e)
{
    lv_obj_t *t = lv_event_get_target_obj(e);
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(t, &a);
    int bw = ui_line(), h = ui_hair();
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_COVER;
    d.bg_color = lv_color_hex(C_HI);
    lv_area_t r = { a.x1 + bw, a.y1 + bw, a.x2 - bw - PT(4), a.y1 + bw + h - 1 };
    lv_draw_rect(l, &d, &r);
    r = (lv_area_t){ a.x1 + bw, a.y1 + bw, a.x1 + bw + h - 1, a.y2 };
    lv_draw_rect(l, &d, &r);
}
static void on_tab(lv_event_t *e)
{
    wm_win_t *w = lv_event_get_user_data(e);
    w->popped = !w->popped;
    tabs_layout();
    win_layout(w);
    win_apply_visibility(w);
    plat_sound(w->popped ? "open" : "close");
    if (w->popped) wm_focus(w); else focus_top();
}
static void tab_ext(lv_event_t *e);
static void tab_build(wm_win_t *w)
{
    lv_obj_t *t = plain_px(s_tablayer, 0, 0, 10, PT(TAB_PT), C_FACE);
    lv_obj_set_width(t, LV_SIZE_CONTENT);
    lv_obj_set_style_border_color(t, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(t, ui_line(), 0);
    lv_obj_set_style_border_side(t, LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_LEFT | LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_set_style_radius(t, PT(4), 0);
    lv_obj_set_style_pad_left(t, PT(6), 0);
    lv_obj_set_style_pad_right(t, PT(10), 0);
    lv_obj_set_layout(t, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(t, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(t, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(t, PT(5), 0);
    lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(t, PT(2));
    const char *icon = "doc";
    for (int i = 0; i < app_count(); i++) { const app_t *a = app_at(i); if (a && w->cfg.app_name && !strcmp(a->name, w->cfg.app_name)) icon = a->icon; }
    lv_obj_t *ic = wm_icon(t, icon, 16);
    lv_obj_remove_flag(ic, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *lb = ui_label(t, w->title_s, T5F_UI, C_INK);
    lv_obj_set_style_max_width(lb, PT(150), 0);
    lv_label_set_long_mode(lb, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_add_event_cb(t, tab_draw, LV_EVENT_DRAW_MAIN_END, NULL);
    lv_obj_add_event_cb(t, on_tab, LV_EVENT_CLICKED, w);
    ui_sounds(t);
    w->tab = t;
    lv_obj_add_event_cb(w->obj, tab_ext, LV_EVENT_REFR_EXT_DRAW_SIZE, w);
}
static void tab_ext(lv_event_t *e)
{
    wm_win_t *w = lv_event_get_user_data(e);
    if (w->popup && w->popped) lv_event_set_ext_draw_size(e, PT(TAB_PT) + ui_line());
}
static void tabs_layout(void)
{
    /* tabs sit side by side from the right, left of the Trash */
    int x = ui_screen_w() - 86;
    for (wm_win_t *w = s_wins; w; w = w->next) {
        if (!w->tab || w->closing) continue;
        lv_obj_update_layout(w->tab);
        int tw = PX2PT(lv_obj_get_width(w->tab));
        x -= tw + 2;
        w->tab_x = LV_MAX(0, x);
        if (!w->popped) {
            if (lv_obj_get_parent(w->tab) != s_tablayer) {
                lv_obj_set_parent(w->tab, s_tablayer);
                lv_obj_remove_flag(w->tab, LV_OBJ_FLAG_FLOATING);
                lv_obj_remove_flag(w->obj, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
                lv_obj_refresh_ext_draw_size(w->obj);
            }
            lv_obj_set_pos(w->tab, PT(w->tab_x), PT(ui_screen_h() - TAB_PT));
        }
    }
    /* an open pop-up window rises from the bottom edge, its tab riding on its top: a child of the
     * window then (drawn outside it), so windows brought in front cover the tab too */
    for (wm_win_t *w = s_wins; w; w = w->next) {
        if (!w->popup || !w->popped) continue;
        win_layout(w);
        if (lv_obj_get_parent(w->tab) != w->obj) {
            lv_obj_add_flag(w->obj, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
            lv_obj_set_parent(w->tab, w->obj);
            lv_obj_add_flag(w->tab, LV_OBJ_FLAG_FLOATING);
            lv_obj_refresh_ext_draw_size(w->obj);    /* drawn (and touched) up to a tab's height outside */
        }
        lv_obj_update_layout(w->obj);
        lv_area_t wc, cc;
        lv_obj_get_coords(w->obj, &wc);
        lv_obj_get_content_coords(w->obj, &cc);
        lv_obj_set_pos(w->tab, wc.x1 + PT(12) - cc.x1, wc.y1 - PT(TAB_PT) + ui_line() - cc.y1);
    }
}
void wm__set_popup(wm_win_t *w, bool popup)
{
    if (w->popup == popup) return;
    w->popup = popup;
    w->zoomed = w->collapsed = false;
    if (popup) { tab_build(w); w->popped = false; }
    else {
        if (w->tab) { lv_obj_delete(w->tab); w->tab = NULL; }
        lv_obj_remove_event_cb_with_user_data(w->obj, tab_ext, w);
        lv_obj_remove_flag(w->obj, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
        lv_obj_refresh_ext_draw_size(w->obj);
        w->popped = false;
        w->y = LV_MIN(w->y, ui_screen_h() - w->h - TAB_PT - 4);
        if (w->y < MENU_PT + 4) w->y = MENU_PT + 4;
    }
    tabs_layout();
    win_layout(w);
    win_apply_visibility(w);
    plat_sound("collapse");
    if (wm__visible(w)) wm_focus(w); else focus_top();
}

/* ---- windows ------------------------------------------------------------------------------ */
wm_win_t *wm_window(const wm_win_cfg_t *cfg)
{
    wm_win_t *w = lv_malloc_zeroed(sizeof *w);
    w->cfg = *cfg;
    snprintf(w->title_s, sizeof w->title_s, "%s", cfg->title ? cfg->title : "");
    if (cfg->info) snprintf(w->info_s, sizeof w->info_s, "%s", cfg->info);
    w->w = cfg->w; w->h = cfg->h;
    if (cfg->x < 0) {
        w->x = 12 + 16 * (s_cascade % 6);
        w->y = MENU_PT + 8 + 14 * (s_cascade % 6);
        s_cascade++;
    } else { w->x = cfg->x; w->y = cfg->y; }
    int sw = ui_screen_w(), sh = ui_screen_h() - TAB_PT;
    if (w->w > sw - 8) w->w = sw - 8;
    if (w->h > sh - MENU_PT - 4) w->h = sh - MENU_PT - 4;
    if (w->x + w->w > sw) w->x = LV_MAX(0, sw - w->w);
    if (w->y + w->h > sh) w->y = LV_MAX(MENU_PT, sh - w->h);

    w->obj = plain_px(s_winlayer, 0, 0, 10, 10, C_FACE);
    lv_obj_add_flag(w->obj, LV_OBJ_FLAG_CLICKABLE);
    ui_frame(w->obj, C_INK);
    ui_bevel(w->obj, false);
    w->tb = plain_px(w->obj, 0, 0, 10, PT(TB_PT), C_FACE);
    lv_obj_add_flag(w->tb, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(w->tb, on_title, LV_EVENT_ALL, w);
    w->stripe_l = plain_px(w->tb, 0, 0, 0, 0, C_FACE);
    w->stripe_r = plain_px(w->tb, 0, 0, 0, 0, C_FACE);
    lv_obj_set_style_bg_image_src(w->stripe_l, s_stripe, 0);
    lv_obj_set_style_bg_image_tiled(w->stripe_l, true, 0);
    lv_obj_set_style_bg_image_src(w->stripe_r, s_stripe, 0);
    lv_obj_set_style_bg_image_tiled(w->stripe_r, true, 0);
    w->title = ui_label(w->tb, w->title_s, T5F_TITLE, C_INK);
    lv_label_set_long_mode(w->title, LV_LABEL_LONG_MODE_DOTS);
    w->bclose = box_make(w->tb, BOX_CLOSE, on_close_box, w);
    w->bzoom = box_make(w->tb, BOX_ZOOM, on_zoom_box, w);
    w->bcoll = box_make(w->tb, BOX_COLLAPSE, on_coll_box, w);
    if (cfg->tb_color) {                       /* a note: its own color, plain, close and collapse only */
        lv_obj_set_style_bg_color(w->tb, lv_color_hex(cfg->tb_color), 0);
        lv_obj_set_style_bg_color(w->obj, lv_color_hex(cfg->tb_color), 0);
        lv_obj_add_flag(w->stripe_l, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(w->stripe_r, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(w->bzoom, LV_OBJ_FLAG_HIDDEN);
    }
    if (cfg->info) {
        w->info = plain_px(w->obj, 0, 0, 10, 10, C_FACE);
        ui_bevel(w->info, false);
        lv_obj_t *l = ui_label(w->info, w->info_s, T5F_META, C_INK);
        lv_obj_center(l);
    }
    w->content = plain_px(w->obj, 0, 0, 10, 10, C_FACE);
    lv_obj_add_flag(w->content, LV_OBJ_FLAG_CLICKABLE);
    if (cfg->resizable) {
        w->grow = plain_px(w->obj, 0, 0, PT(GROW_PT), PT(GROW_PT), C_FACE);
        lv_obj_set_style_bg_opa(w->grow, LV_OPA_TRANSP, 0);
        lv_obj_add_flag(w->grow, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(w->grow, PT(16));    /* a corner zone a fingertip can find */
        lv_obj_add_event_cb(w->grow, grow_draw, LV_EVENT_DRAW_MAIN, NULL);
        lv_obj_add_event_cb(w->grow, on_grow, LV_EVENT_ALL, w);
    }
    w->next = s_wins;
    s_wins = w;
    win_layout(w);
    if (w->grow) lv_obj_move_foreground(w->grow);
    wm_focus(w);
    wm__menubar_refresh();
    plat_sound("open");
    return w;
}

lv_obj_t *wm_content(wm_win_t *w) { return w->content; }
void *wm_user(wm_win_t *w) { return w->cfg.user; }
void wm_set_user(wm_win_t *w, void *user) { w->cfg.user = user; }
void wm_content_size(wm_win_t *w, int *wp, int *hp)
{
    lv_obj_update_layout(w->content);
    if (wp) *wp = PX2PT(lv_obj_get_width(w->content));
    if (hp) *hp = PX2PT(lv_obj_get_height(w->content));
}
int wm_count(void) { int n = 0; for (wm_win_t *w = s_wins; w; w = w->next) if (!w->closing) n++; return n; }
void wm_list(void (*each)(const char *app, const char *title, bool active, void *arg), void *arg)
{
    wm_win_t *a = wm_active();
    for (wm_win_t *w = s_wins; w; w = w->next)
        if (!w->closing) each(w->cfg.app_name ? w->cfg.app_name : "", w->title_s, w == a, arg);
}

/* What an app's windows hold: every object, its styles and texts, and the pixel buffers its images
 * and canvases own (shared icons left out). An estimate from the sizes LVGL asks for. */
static size_t obj_mem(lv_obj_t *o)
{
    size_t n = o->class_p ? o->class_p->instance_size : sizeof(lv_obj_t);
    if (o->spec_attr) n += sizeof(*o->spec_attr) + o->spec_attr->child_cnt * sizeof(lv_obj_t *);
    n += o->style_cnt * sizeof(lv_obj_style_t);
    for (uint32_t i = 0; i < o->style_cnt; i++) {
        const lv_style_t *s = o->styles[i].style;
        if (o->styles[i].is_local && s && s->prop_cnt != 255) n += sizeof(lv_style_t) + s->prop_cnt * (sizeof(lv_style_value_t) + sizeof(lv_style_prop_t));
    }
    if (lv_obj_has_class(o, &lv_label_class)) {
        const lv_label_t *l = (const lv_label_t *)o;
        if (!l->static_txt && l->text) n += strlen(l->text) + 1;
    } else if (lv_obj_has_class(o, &lv_image_class)) {
        const void *src = lv_image_get_src(o);
        if (src && lv_image_src_get_type(src) == LV_IMAGE_SRC_VARIABLE && !wm__icon_buf(src)) {
            const lv_draw_buf_t *b = src;
            if (b->header.flags & LV_IMAGE_FLAGS_ALLOCATED) n += b->data_size;
        }
    }
    uint32_t k = lv_obj_get_child_count(o);
    for (uint32_t i = 0; i < k; i++) n += obj_mem(lv_obj_get_child(o, i));
    return n;
}
int wm_app_memory(wm_app_mem_t *out, int max)
{
    int n = 0;
    for (wm_win_t *w = s_wins; w; w = w->next) {
        if (w->closing) continue;
        const char *app = w->cfg.app_name ? w->cfg.app_name : "";
        int i = 0;
        while (i < n && strcmp(out[i].app, app)) i++;
        if (i == n) { if (n == max) continue; out[n++] = (wm_app_mem_t){ app, 0, 0 }; }
        out[i].bytes += sizeof *w + obj_mem(w->obj) + (w->tab && lv_obj_get_parent(w->tab) != w->obj ? obj_mem(w->tab) : 0);
        out[i].windows++;
    }
    return n;
}

void wm_set_title(wm_win_t *w, const char *t)
{
    snprintf(w->title_s, sizeof w->title_s, "%s", t);
    lv_label_set_text(w->title, w->title_s);
    if (w->tab) { lv_label_set_text(lv_obj_get_child(w->tab, 1), w->title_s); tabs_layout(); }
    win_layout(w);
}

void wm_set_info(wm_win_t *w, const char *info)
{
    if (!w->info) return;
    snprintf(w->info_s, sizeof w->info_s, "%s", info);
    lv_label_set_text(lv_obj_get_child(w->info, 0), w->info_s);
}

static void close_now(void *p)
{
    wm_win_t *w = p;
    bool found = false;
    for (wm_win_t **pp = &s_wins; *pp; pp = &(*pp)->next) if (*pp == w) { *pp = w->next; found = true; break; }
    if (!found) return;
    if (w->cfg.on_close) w->cfg.on_close(w);
    if (w->tab) lv_obj_delete(w->tab);
    lv_obj_delete(w->obj);
    lv_free(w);
    tabs_layout();
    focus_top();
}

void wm_close(wm_win_t *w)
{
    if (!w || w->closing) return;
    w->closing = true;
    win_apply_visibility(w);
    plat_sound("close");
    lv_async_call(close_now, w);     /* never delete an object inside its own event */
}

void wm_fit_height(wm_win_t *w)
{
    lv_obj_update_layout(w->content);
    int bottom = 0;
    uint32_t n = lv_obj_get_child_count(w->content);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *c = lv_obj_get_child(w->content, i);
        if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) continue;
        bottom = LV_MAX(bottom, lv_obj_get_y(c) + lv_obj_get_height(c) + lv_obj_get_style_margin_bottom(c, LV_PART_MAIN));
    }
    bottom += lv_obj_get_style_pad_bottom(w->content, LV_PART_MAIN);   /* a flex column's padding is inside it */
    int cur = lv_obj_get_height(w->content);
    w->h += PX2PT(bottom - cur) + 2;
    /* stay on screen: move up first, then shrink */
    int room = ui_screen_h() - TAB_PT - 2;
    if (w->h > room - MENU_PT - 2) w->h = room - MENU_PT - 2;
    if (w->y + w->h > room) w->y = LV_MAX(MENU_PT + 2, room - w->h);
    win_layout(w);
}

void wm_toggle_collapse(wm_win_t *w)
{
    if (w->popup) return;
    w->collapsed = !w->collapsed;
    plat_sound("collapse");
    win_layout(w);
}

void wm_toggle_zoom(wm_win_t *w)
{
    if (w->popup) wm__set_popup(w, false);
    w->zoomed = !w->zoomed;
    w->collapsed = false;
    plat_sound("click");
    win_layout(w);
}

/* ---- alerts ------------------------------------------------------------------------------- */
static void alert_done(int idx)
{
    wm_alert_cb_t cb = s_alert_cb;
    void *arg = s_alert_arg;
    s_alert_cb = NULL;
    if (s_alert_blocker) { lv_obj_delete_async(s_alert_blocker); s_alert_blocker = NULL; }
    if (cb) cb(idx, arg);
}

static void on_alert_btn(lv_event_t *e) { alert_done((int)(intptr_t)lv_event_get_user_data(e)); }

static void alert_icon_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    int kind = (int)(intptr_t)lv_event_get_user_data(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int w = a.x2 - a.x1, h = a.y2 - a.y1, cx = (a.x1 + a.x2) / 2, l = ui_line();
    lv_draw_line_dsc_t ln;
    lv_draw_line_dsc_init(&ln);
    ln.color = lv_color_hex(C_INK);
    ln.width = l;
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    if (kind == WM_CAUTION) {
        lv_draw_triangle_dsc_t t;
        lv_draw_triangle_dsc_init(&t);
        t.color = lv_color_hex(0xffd23f);
        t.p[0] = (lv_point_precise_t){ cx, a.y1 };
        t.p[1] = (lv_point_precise_t){ a.x2, a.y2 };
        t.p[2] = (lv_point_precise_t){ a.x1, a.y2 };
        lv_draw_triangle(layer, &t);
        ln.p1 = t.p[0]; ln.p2 = t.p[1]; lv_draw_line(layer, &ln);
        ln.p1 = t.p[1]; ln.p2 = t.p[2]; lv_draw_line(layer, &ln);
        ln.p1 = t.p[2]; ln.p2 = t.p[0]; lv_draw_line(layer, &ln);
        ln.width = PT(3);
        ln.p1 = (lv_point_precise_t){ cx, a.y1 + h * 35 / 100 };
        ln.p2 = (lv_point_precise_t){ cx, a.y1 + h * 66 / 100 };
        lv_draw_line(layer, &ln);
        ln.p1 = (lv_point_precise_t){ cx, a.y1 + h * 78 / 100 };
        ln.p2 = (lv_point_precise_t){ cx, a.y1 + h * 85 / 100 };
        lv_draw_line(layer, &ln);
    } else if (kind == WM_STOP) {
        /* octagon from two overlapping rounded squares, white bar across */
        r.bg_opa = LV_OPA_COVER;
        r.bg_color = lv_color_hex(C_DOWN);
        r.border_color = lv_color_hex(C_INK);
        r.border_width = l;
        r.border_opa = LV_OPA_COVER;
        r.radius = w * 30 / 100;
        lv_draw_rect(layer, &r, &a);
        r.border_width = 0;
        r.radius = 0;
        r.bg_color = lv_color_hex(C_HI);
        lv_area_t bar = { a.x1 + w / 5, a.y1 + h * 42 / 100, a.x2 - w / 5, a.y1 + h * 58 / 100 };
        lv_draw_rect(layer, &r, &bar);
    } else {
        /* note: a speech balloon with an "i" */
        r.bg_opa = LV_OPA_COVER;
        r.bg_color = lv_color_hex(C_HI);
        r.border_color = lv_color_hex(C_INK);
        r.border_width = l;
        r.border_opa = LV_OPA_COVER;
        r.radius = PT(6);
        lv_area_t b = { a.x1, a.y1, a.x2, a.y1 + h * 72 / 100 };
        lv_draw_rect(layer, &r, &b);
        lv_draw_triangle_dsc_t t;
        lv_draw_triangle_dsc_init(&t);
        t.color = lv_color_hex(C_HI);
        t.p[0] = (lv_point_precise_t){ a.x1 + w / 4, b.y2 - l };
        t.p[1] = (lv_point_precise_t){ a.x1 + w / 2, b.y2 - l };
        t.p[2] = (lv_point_precise_t){ a.x1 + w / 5, a.y2 };
        lv_draw_triangle(layer, &t);
        ln.p1 = (lv_point_precise_t){ a.x1 + w / 4, b.y2 }; ln.p2 = t.p[2]; lv_draw_line(layer, &ln);
        ln.p1 = (lv_point_precise_t){ a.x1 + w / 2, b.y2 }; lv_draw_line(layer, &ln);
        r.border_width = 0;
        r.radius = 0;
        r.bg_color = lv_color_hex(C_SEL);
        lv_area_t dot = { cx - PT(2), a.y1 + PT(4), cx + PT(1), a.y1 + PT(7) };
        lv_draw_rect(layer, &r, &dot);
        lv_area_t stem = { cx - PT(2), a.y1 + PT(10), cx + PT(1), b.y2 - PT(4) };
        lv_draw_rect(layer, &r, &stem);
    }
}

void wm_alert_kind(int kind, const char *title, const char *message, const char *const *buttons, int count, int def,
                   wm_alert_cb_t cb, void *arg)
{
    wm_menu_close();
    if (s_alert_blocker) lv_obj_delete(s_alert_blocker);
    s_alert_cb = cb; s_alert_arg = arg; s_alert_default = def; s_alert_cancel = 0;
    s_alert_blocker = plain_px(lv_layer_top(), 0, 0, PT(ui_screen_w()), PT(ui_screen_h()), 0);
    lv_obj_set_style_bg_opa(s_alert_blocker, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s_alert_blocker, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *box = lv_obj_create(s_alert_blocker);
    lv_obj_remove_style_all(box);
    lv_obj_set_style_bg_color(box, lv_color_hex(C_FACE), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    ui_frame(box, C_INK);
    ui_bevel(box, false);
    lv_obj_set_width(box, PT(LV_MIN(340, ui_screen_w() - 40)));
    lv_obj_set_height(box, LV_SIZE_CONTENT);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    ui_flex(box, LV_FLEX_FLOW_ROW, 14, 14);
    lv_obj_t *icon = ui_box(box, 0, 0, 32, 32, C_FACE);
    lv_obj_set_style_bg_opa(icon, LV_OPA_TRANSP, 0);
    lv_obj_add_event_cb(icon, alert_icon_draw, LV_EVENT_DRAW_MAIN, (void *)(intptr_t)kind);
    lv_obj_t *col = lv_obj_create(box);
    lv_obj_remove_style_all(col);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    ui_flex(col, LV_FLEX_FLOW_COLUMN, 6, 0);
    lv_obj_remove_flag(col, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *t = ui_label(col, title, T5F_UI, C_INK);
    lv_obj_set_width(t, LV_PCT(100));
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
    if (message && *message) {
        lv_obj_t *m = ui_label(col, message, T5F_BODY, C_INK);
        lv_obj_set_width(m, LV_PCT(100));
        lv_label_set_long_mode(m, LV_LABEL_LONG_MODE_WRAP);
    }
    lv_obj_t *row = lv_obj_create(col);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(row, LV_FLEX_FLOW_ROW, 12, 4);
    lv_obj_set_style_pad_top(row, PT(8), 0);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);
    for (int i = 0; i < count; i++) {
        lv_obj_t *b = ui_button(row, buttons[i], i == def, on_alert_btn, (void *)(intptr_t)i);
        /* a third choice such as "Don't Save" sits apart on the left */
        if (count == 3 && i == 0) lv_obj_set_style_margin_right(b, PT(30), 0);
    }
    if (count == 3) s_alert_cancel = 1;   /* Don't Save, Cancel, Save: Esc is Cancel */
    lv_obj_update_layout(box);
    lv_obj_center(box);
    plat_sound("alert");
}

void wm_alert(const char *title, const char *message, const char *const *buttons, int count, int def,
              wm_alert_cb_t cb, void *arg)
{
    wm_alert_kind(count > 1 ? WM_CAUTION : WM_NOTE, title, message, buttons, count, def, cb, arg);
}

/* ---- touch lock --------------------------------------------------------------------------- */
static uint32_t s_hold_ms;
static void toast_hide(lv_timer_t *t) { if (s_lock_toast) lv_obj_add_flag(s_lock_toast, LV_OBJ_FLAG_HIDDEN); lv_timer_delete(t); }
static void on_lock_blocker(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) {
        s_hold_ms = lv_tick_get();
        lv_obj_remove_flag(s_lock_toast, LV_OBJ_FLAG_HIDDEN);
        lv_timer_create(toast_hide, 2500, NULL);
    } else if (c == LV_EVENT_PRESSING) {
        /* holding the top-right corner (where the lock badge is) for 4 s unlocks */
        lv_point_t p;
        lv_indev_get_point(lv_indev_active(), &p);
        if (p.x > PT(ui_screen_w() - 120) && p.y < PT(MENU_PT + 10) && lv_tick_elaps(s_hold_ms) > 4000)
            wm_set_touch_lock(false);
    }
}

void wm__lock_badge(bool on);
void wm_set_touch_lock(bool on)
{
    s_locked = on;
    if (on) lv_obj_remove_flag(s_lock_blocker, LV_OBJ_FLAG_HIDDEN);
    else {
        lv_obj_add_flag(s_lock_blocker, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_lock_toast, LV_OBJ_FLAG_HIDDEN);
    }
    wm__lock_badge(on);
    plat_sound("click");
}
bool wm_touch_locked(void) { return s_locked; }

static void lock_build(void)
{
    s_lock_blocker = plain_px(lv_layer_sys(), 0, 0, PT(ui_screen_w()), PT(ui_screen_h()), 0);
    lv_obj_set_style_bg_opa(s_lock_blocker, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s_lock_blocker, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_lock_blocker, on_lock_blocker, LV_EVENT_ALL, NULL);
    lv_obj_add_flag(s_lock_blocker, LV_OBJ_FLAG_HIDDEN);
    s_lock_toast = plain_px(lv_layer_sys(), 0, 0, 10, 10, C_NOTE);
    lv_obj_set_size(s_lock_toast, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_border_color(s_lock_toast, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(s_lock_toast, ui_line(), 0);
    lv_obj_set_style_pad_all(s_lock_toast, PT(8), 0);
    ui_label(s_lock_toast, "Touch is locked. Press Ctrl L, or hold the top-right corner for 4 s.", T5F_BODY, C_INK);
    lv_obj_align(s_lock_toast, LV_ALIGN_BOTTOM_MID, 0, -PT(30));
    lv_obj_add_flag(s_lock_toast, LV_OBJ_FLAG_HIDDEN);
}

/* ---- control strip: icon modules with pop-up menus, and a handle that folds it away -------- */
enum { MOD_VOL, MOD_BRIGHT, MOD_LOCK, MOD_SD, MOD_REC, MOD_N };
static const char *const MOD_ICON[MOD_N] = { "speaker", "bright", "lock", "sd", "recorder" };
static int s_vol_level(void) { return (s_volume * 7 + 50) / 100; }

static void mod_pick(int idx, void *arg)
{
    int mod = (int)(intptr_t)arg;
    if (idx < 0) return;
    if (mod == MOD_VOL) {
        int lvls[] = { 7, 6, 5, 4, 3, 2, 1, -1, 0 };
        if (idx > 8 || lvls[idx] < 0) return;
        s_volume = lvls[idx] * 100 / 7;
        plat_set_volume(s_volume);
        plat_setting_set("volume", s_volume);
        plat_sound("volume");
    } else if (mod == MOD_BRIGHT) {
        if (idx > 4) { app_open("panels", "display"); return; }
        int v = (5 - idx) * 20;
        plat_set_brightness(v);
        plat_setting_set("bright", v);
    } else if (mod == MOD_LOCK) {
        if (idx == 0) wm_set_touch_lock(true);
        else if (idx == 2) app_open("panels", "touch");
    } else if (mod == MOD_SD) {
        if (idx == 2) app_open("files", "/sd");
    } else if (mod == MOD_REC) {
        if (idx == 3) { app_open("recorder", NULL); return; }
        if (idx == 4) { app_open("files", "/sd/logs"); return; }
        if (rec_active()) { if (idx == 1) rec_stop(); return; }
        rec_cfg_t c = { 0 };
        if (idx == 0) c.interval_ms = 1000;
        else if (idx == 1) c.interval_ms = 10000;
        else return;
        if (!rec_start(&c)) {
            rec_status_t st;
            rec_status(&st);
            static const char *const ok[] = { "OK" };
            wm_alert_kind(WM_STOP, "Recording couldn't start.", st.error, ok, 1, 0, NULL, NULL);
        }
    }
}

static void mod_event(lv_event_t *e)
{
    lv_obj_t *m = lv_event_get_current_target_obj(e);
    int mod = (int)(intptr_t)lv_event_get_user_data(e);
    lv_event_code_t c = lv_event_get_code(e);
    if (c != LV_EVENT_PRESSED) { wm_menu_event(e); return; }
    static char info[64];
    wm_item_t it[10];
    int n = 0;
    memset(it, 0, sizeof it);
    if (mod == MOD_VOL) {
        static const char *const L[] = { "Volume 7", "Volume 6", "Volume 5", "Volume 4", "Volume 3", "Volume 2", "Volume 1" };
        int cur = s_volume ? s_vol_level() : -1;
        for (int i = 0; i < 7; i++) it[n++] = (wm_item_t){ .label = L[i], .checked = cur == 7 - i };
        it[n++] = (wm_item_t){ 0 };
        it[n++] = (wm_item_t){ .label = "Mute", .checked = s_volume == 0 };
    } else if (mod == MOD_BRIGHT) {
        static const char *const L[] = { "Brightness 5", "Brightness 4", "Brightness 3", "Brightness 2", "Brightness 1" };
        int cur = (plat_setting_get("bright", 80) + 10) / 20;
        for (int i = 0; i < 5; i++) it[n++] = (wm_item_t){ .label = L[i], .checked = cur == 5 - i };
        it[n++] = (wm_item_t){ .label = "Display..." };
    } else if (mod == MOD_LOCK) {
        it[n++] = (wm_item_t){ .label = "Lock Touch", .shortcut = "Ctrl L" };
        it[n++] = (wm_item_t){ 0 };
        it[n++] = (wm_item_t){ .label = "Touch & Keyboard..." };
    } else if (mod == MOD_SD) {
        uint64_t tot, fr;
        if (plat_volume_space("/sd", &tot, &fr)) snprintf(info, sizeof info, "microSD \xc2\xb7 %.1f GB free", fr / 1e9);
        else snprintf(info, sizeof info, "No microSD card");
        it[n++] = (wm_item_t){ .label = info, .disabled = true };
        it[n++] = (wm_item_t){ 0 };
        it[n++] = (wm_item_t){ .label = "Open microSD", .disabled = !strncmp(info, "No", 2) };
    } else {
        if (rec_active()) {
            rec_status_t st;
            rec_status(&st);
            snprintf(info, sizeof info, "Recording \xc2\xb7 %lu rows", (unsigned long)st.rows);
            it[n++] = (wm_item_t){ .label = info, .disabled = true };
            it[n++] = (wm_item_t){ .label = "Stop Recording" };
        } else {
            it[n++] = (wm_item_t){ .label = "Record Sensors Every Second" };
            it[n++] = (wm_item_t){ .label = "Record Every 10 Seconds" };
        }
        it[n++] = (wm_item_t){ 0 };
        it[n++] = (wm_item_t){ .label = "Recorder..." };
        it[n++] = (wm_item_t){ .label = "Open Logs Folder" };
    }
    wm_popup_menu(m, it, n, -1, mod_pick, (void *)(intptr_t)mod);
}

static void strip_rec_changed(void)
{
    if (!s_strip_rec_dot) return;
    if (rec_active()) lv_obj_remove_flag(s_strip_rec_dot, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s_strip_rec_dot, LV_OBJ_FLAG_HIDDEN);
}

/* The handle, as pixel art (one character a point): a square tab whose outer end has both corners
 * cut at 45 degrees, bevelled, with three grip ridges. K outline, W highlight, G face, D shadow,
 * R/L a ridge's dark and light sides, . clear. Drawn point by point onto whole pixels, so the
 * chamfers stay crisp at any scale. */
#define HANDLE_W 16
static const char *const HANDLE[STRIP_PT] = {
    "KKKKKKKKKKKK....",
    "WWWWWWWWWWWWK...",
    "GGGGGGGGGGGGDK..",
    "GGGGGGGGGGGGGDK.",
    "GGGGGGGGGGGGGGDK",
    "GGGGRLGRLGRLGGDK",
    "GGGGRLGRLGRLGGDK",
    "GGGGRLGRLGRLGGDK",
    "GGGGRLGRLGRLGGDK",
    "GGGGRLGRLGRLGGDK",
    "GGGGRLGRLGRLGGDK",
    "GGGGRLGRLGRLGGDK",
    "GGGGRLGRLGRLGGDK",
    "GGGGRLGRLGRLGGDK",
    "GGGGRLGRLGRLGGDK",
    "GGGGGGGGGGGGGGDK",
    "GGGGGGGGGGGGGDK.",
    "GGGGGGGGGGGGDK..",
    "DDDDDDDDDDDDK...",
    "KKKKKKKKKKKK....",
};
_Static_assert(STRIP_PT == 20, "HANDLE has a row per point of the strip's height");
static lv_draw_buf_t *s_handle_img[2];      /* normal, pressed */
static lv_draw_buf_t *handle_img(bool pressed)
{
    int w = PT(HANDLE_W), h = PT(STRIP_PT);
    lv_draw_buf_t *old = s_handle_img[pressed];
    if (old && (int)old->header.w == w && (int)old->header.h == h) return old;
    if (old) { lv_image_cache_drop(old); lv_draw_buf_destroy(old); s_handle_img[pressed] = NULL; }   /* the scale changed */
    lv_draw_buf_t *b = lv_draw_buf_create((uint32_t)w, (uint32_t)h, LV_COLOR_FORMAT_ARGB8888, LV_STRIDE_AUTO);
    if (!b) return NULL;
    for (int y = 0; y < STRIP_PT; y++)
        for (int x = 0; x < HANDLE_W; x++) {
            uint32_t c;
            switch (HANDLE[y][x]) {
            case 'K': c = 0xff000000u | C_INK; break;
            case 'W': c = 0xff000000u | (pressed ? C_SH : C_HI); break;
            case 'G': c = 0xff000000u | (pressed ? C_PRESS_BG : C_FACE); break;
            case 'D': case 'R': c = 0xff000000u | (pressed ? 0x606060 : C_SH); break;
            case 'L': c = 0xff000000u | (pressed ? 0xb0b0b0 : C_HI); break;
            default: c = 0; break;
            }
            for (int py = PT(y); py < PT(y + 1); py++) {
                uint32_t *row = (uint32_t *)(b->data + (size_t)py * b->header.stride);
                for (int px = PT(x); px < PT(x + 1); px++) row[px] = c;
            }
        }
    lv_draw_buf_flush_cache(b, NULL);
    s_handle_img[pressed] = b;
    return b;
}
static void handle_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_draw_buf_t *b = handle_img(lv_obj_has_state(o, LV_STATE_PRESSED));
    if (!b) return;
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    a.x2 = a.x1 + (int32_t)b->header.w - 1;
    a.y2 = a.y1 + (int32_t)b->header.h - 1;
    lv_draw_image_dsc_t d;
    lv_draw_image_dsc_init(&d);
    d.src = b;
    lv_draw_image(lv_event_get_layer(e), &d, &a);
}
static void strip_layout(void)
{
    if (s_strip_open) lv_obj_remove_flag(s_strip_mods, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_strip_mods, LV_OBJ_FLAG_HIDDEN);
}
static void on_strip_handle(lv_event_t *e) { (void)e; s_strip_open = !s_strip_open; strip_layout(); plat_sound("collapse"); }

static void strip_build(void)
{
    s_strip = plain_px(s_desk, 0, 0, 10, PT(STRIP_PT), 0);
    lv_obj_set_style_bg_opa(s_strip, LV_OPA_TRANSP, 0);
    lv_obj_set_size(s_strip, LV_SIZE_CONTENT, PT(STRIP_PT));
    lv_obj_align(s_strip, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_layout(s_strip, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(s_strip, LV_FLEX_FLOW_ROW);
    s_strip_mods = plain_px(s_strip, 0, 0, 10, PT(STRIP_PT), 0xd6d6d6);
    lv_obj_set_size(s_strip_mods, LV_SIZE_CONTENT, PT(STRIP_PT));
    lv_obj_set_style_border_color(s_strip_mods, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(s_strip_mods, ui_line(), 0);
    lv_obj_set_style_border_side(s_strip_mods, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_layout(s_strip_mods, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(s_strip_mods, LV_FLEX_FLOW_ROW);
    for (int i = 0; i < MOD_N; i++) {
        lv_obj_t *m = plain_px(s_strip_mods, 0, 0, PT(28), LV_PCT(100), 0xd6d6d6);
        lv_obj_set_style_bg_color(m, lv_color_hex(C_PRESS_BG), LV_STATE_PRESSED);
        lv_obj_set_style_border_side(m, LV_BORDER_SIDE_RIGHT, 0);
        lv_obj_set_style_border_color(m, lv_color_hex(C_SH), 0);
        lv_obj_set_style_border_width(m, ui_hair(), 0);
        lv_obj_add_flag(m, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(m, LV_OBJ_FLAG_PRESS_LOCK);
        lv_obj_set_ext_click_area(m, PT(2));
        ui_bevel(m, false);
        lv_obj_t *ic = wm_icon(m, MOD_ICON[i], 16);
        lv_obj_remove_flag(ic, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_center(ic);
        static const lv_event_code_t codes[] = { LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST };
        for (int k = 0; k < 4; k++) lv_obj_add_event_cb(m, mod_event, codes[k], (void *)(intptr_t)i);
        static const char *const help[MOD_N][2] = {
            { "Volume", "Tap to choose how loud Bench OS plays sounds." },
            { "Brightness", "Tap to choose the screen brightness." },
            { "Touch lock", "Lock the screen against touches. Unlock with Ctrl L." },
            { "microSD", "Free space on the card, and a shortcut to open it." },
            { "Recorder", "Log every sensor to a CSV file on the card. A red dot means it's recording." },
        };
        wm_help(m, help[i][0], help[i][1]);
        if (i == MOD_REC) {
            s_strip_rec_dot = plain_px(m, 0, 0, PT(6), PT(6), C_DOWN);
            lv_obj_set_style_radius(s_strip_rec_dot, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_border_color(s_strip_rec_dot, lv_color_hex(C_HI), 0);
            lv_obj_set_style_border_width(s_strip_rec_dot, ui_hair(), 0);
            lv_obj_align(s_strip_rec_dot, LV_ALIGN_TOP_RIGHT, -PT(2), PT(2));
        }
    }
    /* the handle: a square tab with ridges and a chamfered outer corner (drawn in handle_draw);
     * it stays at the left edge when the strip folds */
    s_strip_handle = plain_px(s_strip, 0, 0, PT(16), PT(STRIP_PT), 0xd6d6d6);
    lv_obj_set_style_bg_opa(s_strip_handle, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s_strip_handle, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(s_strip_handle, PT(8));
    lv_obj_add_event_cb(s_strip_handle, handle_draw, LV_EVENT_DRAW_MAIN_END, NULL);
    lv_obj_add_event_cb(s_strip_handle, on_strip_handle, LV_EVENT_CLICKED, NULL);
    ui_sounds(s_strip_handle);
    wm_help(s_strip_handle, "Control strip", "Tap the handle to fold the strip away or bring it back.");
    rec_on_change(strip_rec_changed);
    strip_rec_changed();
    strip_layout();
}

/* ---- desktop icons ------------------------------------------------------------------------ */
/* Icons sit on a grid of cells from the top-right corner down, then leftwards (the Trash at the
 * bottom right). Drag one to move it (dropped on a taken cell, it goes to the nearest free one). App
 * icons are added from the Applications window and leave by their menu or by being dropped on the
 * Trash. Chosen cells and app icons are kept in /data/desktop.txt. */
#define DESK_FILE "/data/desktop.txt"
#define CELL_W 86                 /* room for a long name ("Applications" in the open mono font) and its padding */
#define CELL_H 54
static uint32_t s_icon_tap_ms;
static int s_icon_tap = -1;
static lv_obj_t *s_icon_objs[MAX_ICONS];
static bool s_icon_hidden[MAX_ICONS];
static signed char s_cell[MAX_ICONS][2];   /* the cell chosen for it (col, row), or -1: wherever is free */
static signed char s_at[MAX_ICONS][2];     /* where it is now */
static bool s_desk_loaded, s_drag_on, s_dragged;
static lv_point_t s_drag_start, s_drag_org;

static int grid_rows(void) { return LV_MAX(1, (ui_screen_h() - MENU_PT - 12) / CELL_H); }
static int grid_cols(void) { return LV_MAX(1, (ui_screen_w() - 8) / CELL_W); }
static int cell_x(int col) { return ui_screen_w() - CELL_W - 2 - col * CELL_W; }
static int cell_y(int row) { return MENU_PT + 8 + row * CELL_H; }
static bool is_trash(int i) { return !strcmp(s_icons[i].icon, "trash"); }
static bool icon_live(int i) { return s_icon_objs[i] && !s_icon_hidden[i]; }
static int icon_in_cell(int c, int r, int except)
{
    for (int k = 0; k < s_icons_n; k++)
        if (k != except && icon_live(k) && s_at[k][0] == c && s_at[k][1] == r) return k;
    return -1;
}

static void icon_select(int i)
{
    for (int k = 0; k < s_icons_n; k++) {
        if (!s_icon_objs[k]) continue;
        lv_obj_t *lab = lv_obj_get_child(s_icon_objs[k], 1);
        bool sel = k == i;
        lv_obj_set_style_bg_color(lab, lv_color_hex(sel ? C_INK : C_HI), 0);
        lv_obj_set_style_text_color(lab, lv_color_hex(sel ? C_HI : C_INK), 0);
        lv_obj_set_style_image_recolor_opa(lv_obj_get_child(s_icon_objs[k], 0), sel ? LV_OPA_40 : LV_OPA_TRANSP, 0);
    }
}

static void desk_icons_layout(void)
{
    int rows = grid_rows(), cols = grid_cols();
    for (int i = 0; i < s_icons_n; i++) s_at[i][0] = s_at[i][1] = -1;
    /* first the icons with a cell of their own */
    for (int i = 0; i < s_icons_n; i++) {
        if (!icon_live(i)) continue;
        int c = s_cell[i][0], r = s_cell[i][1];
        if (c < 0 && is_trash(i)) { c = 0; r = rows - 1; }
        if (c >= 0 && c < cols && r >= 0 && r < rows && icon_in_cell(c, r, i) < 0) { s_at[i][0] = (signed char)c; s_at[i][1] = (signed char)r; }
    }
    /* then the rest, in order, in the first free cells down the right edge */
    for (int i = 0; i < s_icons_n; i++) {
        if (!icon_live(i) || s_at[i][0] >= 0) continue;
        for (int c = 0; c < cols && s_at[i][0] < 0; c++)
            for (int r = 0; r < rows; r++)
                if (icon_in_cell(c, r, i) < 0) { s_at[i][0] = (signed char)c; s_at[i][1] = (signed char)r; break; }
    }
    for (int i = 0; i < s_icons_n; i++)
        if (icon_live(i) && s_at[i][0] >= 0) lv_obj_set_pos(s_icon_objs[i], PT(cell_x(s_at[i][0])), PT(cell_y(s_at[i][1])));
}

static void desk_save(void)
{
    char real[200];
    plat_path(DESK_FILE, real, sizeof real);
    FILE *f = fopen(real, "w");
    if (!f) return;
    for (int i = 0; i < s_icons_n; i++) {
        if (s_icons[i].alias) fprintf(f, "app\t%s\t%d\t%d\n", (const char *)s_icons[i].arg, s_cell[i][0], s_cell[i][1]);
        else if (s_cell[i][0] >= 0) fprintf(f, "pos\t%s\t%d\t%d\n", s_icons[i].label, s_cell[i][0], s_cell[i][1]);
    }
    fclose(f);
}

/* app icons */
static const app_t *app_by_id(const char *id)
{
    for (int i = 0; i < app_count(); i++) if (!strcmp(app_at(i)->id, id)) return app_at(i);
    return NULL;
}
static int alias_index(const char *id)
{
    for (int i = 0; i < s_icons_n; i++) if (s_icons[i].alias && !strcmp((const char *)s_icons[i].arg, id)) return i;
    return -1;
}
static void alias_open(void *arg) { app_open((const char *)arg, NULL); }
static void desk_icons_build(void);
static void icons_rebuild(void *arg)
{
    (void)arg;
    for (int i = 0; i < MAX_ICONS; i++) if (s_icon_objs[i]) { lv_obj_delete(s_icon_objs[i]); s_icon_objs[i] = NULL; }
    s_icon_tap = -1;
    desk_icons_build();
    desk_icons_layout();
}
static void icon_remove(int i)
{
    for (int k = i; k + 1 < s_icons_n; k++) {
        s_icons[k] = s_icons[k + 1];
        s_icon_hidden[k] = s_icon_hidden[k + 1];
        s_cell[k][0] = s_cell[k + 1][0]; s_cell[k][1] = s_cell[k + 1][1];
    }
    s_icons_n--;
    desk_save();
    lv_async_call(icons_rebuild, NULL);   /* the objects (one may be in its own event) go later */
}
static void alias_remove(void *arg) { int i = alias_index(arg); if (i >= 0) icon_remove(i); }
static void alias_context(void *arg, int x, int y)
{
    wm_item_t it[] = { { .label = "Open", .fn = alias_open, .arg = arg }, { 0 }, { .label = "Remove from Desktop", .fn = alias_remove, .arg = arg } };
    wm_context_menu(it, 3, x, y);
}
static bool alias_add(const app_t *a, int c, int r)
{
    if (!a || s_icons_n >= MAX_ICONS || alias_index(a->id) >= 0) return false;
    int i = s_icons_n++;
    s_icons[i] = (dicon_t){ a->name, a->icon, alias_open, (void *)a->id, alias_context, true };
    s_icon_hidden[i] = false;
    s_cell[i][0] = (signed char)c; s_cell[i][1] = (signed char)r;
    return true;
}
bool wm_desktop_has_app(const char *id) { return alias_index(id) >= 0; }
bool wm_desktop_add_app(const char *id)
{
    if (!alias_add(app_by_id(id), -1, -1)) return false;
    icons_rebuild(NULL);
    int i = s_icons_n - 1;
    s_cell[i][0] = s_at[i][0]; s_cell[i][1] = s_at[i][1];   /* stays in the cell it found */
    desk_save();
    plat_sound("drop");
    return true;
}
void wm_desktop_remove_app(const char *id) { alias_remove((void *)id); }

/* the saved layout, or the first time, Applications and Dashboards as app icons */
static void desk_load(void)
{
    for (int i = 0; i < MAX_ICONS; i++) s_cell[i][0] = s_cell[i][1] = -1;
    char real[200], line[160];
    plat_path(DESK_FILE, real, sizeof real);
    FILE *f = fopen(real, "r");
    if (!f) {
        alias_add(app_by_id("launcher"), -1, -1);
        alias_add(app_by_id("dashboards"), -1, -1);
        return;
    }
    while (fgets(line, sizeof line, f)) {
        char kind[8], name[64];
        int c = -1, r = -1;
        if (sscanf(line, "%7[^\t]\t%63[^\t]\t%d\t%d", kind, name, &c, &r) < 2) continue;
        if (!strcmp(kind, "app")) alias_add(app_by_id(name), c, r);
        else if (!strcmp(kind, "pos"))
            for (int i = 0; i < s_icons_n; i++)
                if (!s_icons[i].alias && !strcmp(s_icons[i].label, name)) { s_cell[i][0] = (signed char)c; s_cell[i][1] = (signed char)r; }
    }
    fclose(f);
}

/* dropped at the end of a drag: the cell nearest its middle, or the nearest free one */
static void icon_drop(int i)
{
    lv_obj_t *o = s_icon_objs[i];
    int rows = grid_rows(), cols = grid_cols();
    int px = PX2PT(lv_obj_get_x(o)), py = PX2PT(lv_obj_get_y(o));
    int c = LV_CLAMP(0, (cell_x(0) - px + CELL_W / 2) / CELL_W, cols - 1);
    int r = LV_CLAMP(0, (py - cell_y(0) + CELL_H / 2) / CELL_H, rows - 1);
    if (cell_x(0) - px + CELL_W / 2 < 0) c = 0;
    if (py - cell_y(0) + CELL_H / 2 < 0) r = 0;
    int t = icon_in_cell(c, r, i);
    if (t >= 0 && is_trash(t) && s_icons[i].alias) {       /* an app icon dropped on the Trash leaves */
        plat_sound("trash");
        icon_remove(i);
        return;
    }
    if (t >= 0) {
        int best = -1;
        for (int cc = 0; cc < cols; cc++)
            for (int rr = 0; rr < rows; rr++) {
                if (icon_in_cell(cc, rr, i) >= 0) continue;
                int d = (cc - c) * (cc - c) * CELL_W * CELL_W + (rr - r) * (rr - r) * CELL_H * CELL_H;
                if (best < 0 || d < best) { best = d; t = cc * 256 + rr; }
            }
        if (best < 0) { desk_icons_layout(); return; }    /* no room: back where it was */
        c = t / 256; r = t % 256;
    }
    plat_sound("drop");
    s_cell[i][0] = (signed char)c; s_cell[i][1] = (signed char)r;
    desk_icons_layout();
    desk_save();
}

static void on_dicon(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    lv_event_code_t c = lv_event_get_code(e);
    lv_obj_t *o = lv_event_get_current_target_obj(e);
    lv_indev_t *in = lv_indev_active();
    if (c == LV_EVENT_PRESSED) {
        icon_select(i);
        s_drag_on = s_dragged = false;
        if (in) lv_indev_get_point(in, &s_drag_start);
        s_drag_org.x = lv_obj_get_x(o); s_drag_org.y = lv_obj_get_y(o);
        return;
    }
    if (c == LV_EVENT_PRESSING && in) {
        lv_point_t p;
        lv_indev_get_point(in, &p);
        int dx = p.x - s_drag_start.x, dy = p.y - s_drag_start.y;
        if (!s_drag_on && dx * dx + dy * dy < PT(6) * PT(6)) return;
        if (!s_drag_on) { s_drag_on = s_dragged = true; s_icon_tap = -1; wm_menu_close(); }
        lv_obj_set_pos(o, s_drag_org.x + dx, s_drag_org.y + dy);
        return;
    }
    if ((c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) && s_drag_on) {
        s_drag_on = false;
        icon_drop(i);
        return;
    }
    if (c == LV_EVENT_LONG_PRESSED) {
        if (s_drag_on) return;
        s_icon_tap = -1;
        if (s_icons[i].context) {
            lv_point_t p;
            lv_indev_get_point(in, &p);
            s_icons[i].context(s_icons[i].arg, p.x, p.y);
        }
        return;
    }
    if (c != LV_EVENT_SHORT_CLICKED || s_dragged) return;
    if (s_icon_tap == i && lv_tick_elaps(s_icon_tap_ms) < 450) {
        s_icon_tap = -1;
        plat_sound("open");
        if (s_icons[i].open) s_icons[i].open(s_icons[i].arg);
    } else { s_icon_tap = i; s_icon_tap_ms = lv_tick_get(); }
}

static void on_desk(lv_event_t *e) { if (lv_event_get_target_obj(e) == s_desk || lv_event_get_target_obj(e) == s_winlayer) icon_select(-1); }

static void desk_icons_build(void)
{
    if (!s_desk_loaded) { s_desk_loaded = true; desk_load(); }
    for (int i = 0; i < s_icons_n; i++) {
        lv_obj_t *c = lv_obj_create(s_desk);
        lv_obj_remove_style_all(c);
        lv_obj_set_size(c, PT(CELL_W), LV_SIZE_CONTENT);    /* the whole cell: a long name with its padding fits */
        lv_obj_set_layout(c, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(c, PT(2), 0);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(c, LV_OBJ_FLAG_PRESS_LOCK);
        lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(c, on_dicon, LV_EVENT_ALL, (void *)(intptr_t)i);
        lv_obj_t *ic = wm_icon(c, s_icons[i].icon, 32);
        lv_obj_remove_flag(ic, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_image_recolor(ic, lv_color_hex(C_INK), 0);
        lv_obj_t *lab = ui_label(c, s_icons[i].label, T5F_META, C_INK);
        lv_obj_set_style_bg_color(lab, lv_color_hex(C_HI), 0);
        lv_obj_set_style_bg_opa(lab, LV_OPA_COVER, 0);
        lv_obj_set_style_pad_hor(lab, PT(2), 0);
        s_icon_objs[i] = c;
        if (s_icon_hidden[i]) lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
        if (s_winlayer) lv_obj_move_to_index(c, (int32_t)i);   /* rebuilt: back under the windows */
    }
}

void wm_desktop_icon_show(const char *label, bool show)
{
    for (int i = 0; i < s_icons_n; i++) {
        if (strcmp(s_icons[i].label, label)) continue;
        if (s_icon_hidden[i] == !show) return;
        s_icon_hidden[i] = !show;
        if (s_icon_objs[i]) { if (show) lv_obj_remove_flag(s_icon_objs[i], LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s_icon_objs[i], LV_OBJ_FLAG_HIDDEN); }
    }
    desk_icons_layout();
}

void wm_desktop_icon(const char *label, const char *icon, void (*open)(void *), void *arg)
{
    wm_desktop_icon_ex(label, icon, open, arg, NULL);
}
void wm_desktop_icon_ex(const char *label, const char *icon, void (*open)(void *), void *arg, void (*context)(void *, int, int))
{
    if (s_icons_n < MAX_ICONS) s_icons[s_icons_n++] = (dicon_t){ label, icon, open, arg, context, false };
}

/* ---- keys ----------------------------------------------------------------------------------- */
static void cycle_windows(void)
{
    int n = lv_obj_get_child_count(s_winlayer);
    for (int i = 0; i < n; i++) {
        wm_win_t *w = win_of(lv_obj_get_child(s_winlayer, i));
        if (wm__visible(w)) { wm_focus(w); return; }
    }
}

bool wm_modal(void) { return s_alert_blocker != NULL || wm_menu_open(); }

bool wm_key(uint32_t key, uint8_t mods)
{
    bool ctrl = mods & MOD_CTRL;
    if (ctrl && (key == 'l' || key == 'L')) { wm_set_touch_lock(!s_locked); return true; }
    if (s_alert_blocker) {
        if (key == LV_KEY_ENTER) alert_done(s_alert_default);
        else if (key == LV_KEY_ESC || (ctrl && key == '.')) alert_done(s_alert_cancel);
        return true;
    }
    if (wm__menus_key(key)) return true;
    wm_win_t *w = wm_active();
    if (ctrl) {
        if ((key == 'w' || key == 'W') && w) { wm_close(w); return true; }
        if ((key == 'm' || key == 'M') && w) { wm_toggle_collapse(w); return true; }
        if ((key == 'z' || key == 'Z') && w) { wm_toggle_zoom(w); return true; }
        if (key == LV_KEY_NEXT || key == '\t') { cycle_windows(); return true; }
        if (w && w->cfg.on_key) { w->cfg.on_key(w, key, mods); return true; }
    }
    return false;
}

/* ---- wallpaper ------------------------------------------------------------------------------ */
/* The 8 px pattern repeated over a 128 px tile: LVGL draws a tiled background one tile at a time, and
 * an 8 px tile made a full-screen redraw about 14,000 image draws (half a second) and each strip of a
 * drag outline over a hundred. */
#define TILE_PX 128
static lv_draw_buf_t *s_tile;
static int s_wall;
static void pic_apply(void);
int wm_wallpaper(void) { return s_wall; }
void wm_set_wallpaper(int idx)
{
    static const uint32_t base[] = { 0x34428e, 0x5d64b8, 0x55575e, 0x3d6f73 };
    if (idx < 0 || idx > 3) idx = 0;
    s_wall = idx;
    uint32_t b = base[idx];
    uint16_t c0 = rgb565(b), hi = rgb565(b + 0x0e0e0e), lo = rgb565(b - 0x0a0a0a);
    lv_obj_set_style_bg_color(s_desk, lv_color_hex(b), 0);
    lv_obj_set_style_bg_image_src(s_desk, NULL, 0);
    if (!s_tile) s_tile = lv_draw_buf_create(TILE_PX, TILE_PX, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
    if (idx != 0 && s_tile) {
        for (int y = 0; y < TILE_PX; y++) {
            uint16_t *row = (uint16_t *)(s_tile->data + (size_t)y * s_tile->header.stride);
            for (int x = 0; x < TILE_PX; x++) {
                int px = x & 7, py = y & 7;
                uint16_t v = c0;
                if (idx == 1) v = (px == 1 && py == 1) ? hi : (px == 5 && py == 5) ? lo : c0;   /* weave dots */
                else if (idx == 2) v = ((px + py) % 4 == 0) ? hi : c0;                        /* diagonal */
                else if (idx == 3) v = (px == 0 || py == 0) ? hi : c0;                        /* bench grid */
                row[x] = v;
            }
        }
        lv_draw_buf_flush_cache(s_tile, NULL);
        lv_image_cache_drop(s_tile);                         /* same buffer, new pixels */
        lv_obj_set_style_bg_image_src(s_desk, s_tile, 0);
        lv_obj_set_style_bg_image_tiled(s_desk, true, 0);
    }
    lv_obj_invalidate(s_desk);
    pic_apply();                                              /* a desktop picture covers the pattern */
}

/* ---- full screen: an app takes the whole screen (and the Tab5: plat_exclusive) ------------------ */
static lv_obj_t *s_full;
lv_obj_t *wm_fullscreen_begin(void)
{
    if (s_full) return s_full;
    wm_menu_close();
    /* on the screen itself (a video plane's fast path needs that), with the top layer (menu bar,
     * strip) hidden over it */
    s_full = plain_px(lv_screen_active(), 0, 0, PT(ui_screen_w()), PT(ui_screen_h()), C_INK);
    lv_obj_add_flag(s_full, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_move_foreground(s_full);
    lv_obj_add_flag(lv_layer_top(), LV_OBJ_FLAG_HIDDEN);
    if (s_desk) lv_obj_add_flag(s_desk, LV_OBJ_FLAG_HIDDEN);   /* nothing under it asks to be drawn */
    plat_exclusive(true);
    return s_full;
}
void wm_fullscreen_end(void)
{
    if (!s_full) return;
    lv_obj_delete(s_full);
    s_full = NULL;
    lv_obj_remove_flag(lv_layer_top(), LV_OBJ_FLAG_HIDDEN);
    if (s_desk) lv_obj_remove_flag(s_desk, LV_OBJ_FLAG_HIDDEN);
    plat_exclusive(false);
    lv_obj_invalidate(lv_screen_active());
}
bool wm_fullscreen(void) { return s_full != NULL; }

/* ---- desktop picture: a picture file tiled, filling (cropped to cover) or stretched ------------ */
#define DESK_PIC_FILE "/data/desktop-picture.txt"    /* line 1: the mode (0 tile, 1 fill, 2 stretch); line 2: the path */
static lv_draw_buf_t *s_pic;                          /* composed at the screen's size */
static bool s_pic_tried;

bool wm_desktop_picture(char *path, size_t n, int *mode)
{
    char real[200], line[200];
    plat_path(DESK_PIC_FILE, real, sizeof real);
    FILE *f = fopen(real, "r");
    if (!f) return false;
    int m = 1;
    bool ok = fgets(line, sizeof line, f) && sscanf(line, "%d", &m) == 1 && fgets(line, sizeof line, f);
    fclose(f);
    if (!ok) return false;
    line[strcspn(line, "\r\n")] = 0;
    if (path) snprintf(path, n, "%s", line);
    if (mode) *mode = LV_CLAMP(0, m, 2);
    return line[0] != 0;
}
/* the average of a few samples across the source rectangle each screen pixel covers */
static void pic_compose(lv_draw_buf_t *dst, const uint16_t *src, int sw, int sh, int mode)
{
    int W = dst->header.w, H = dst->header.h;
    double fx0 = 0, fy0 = 0, fw = sw, fh = sh;               /* the part of the picture that's shown */
    if (mode == 1) {                                          /* fill: cover the screen, centered, cropping the rest */
        double k = LV_MAX((double)W / sw, (double)H / sh);
        fw = W / k; fh = H / k; fx0 = (sw - fw) / 2; fy0 = (sh - fh) / 2;
    }
    for (int y = 0; y < H; y++) {
        uint16_t *d = (uint16_t *)(dst->data + y * dst->header.stride);
        if (mode == 0) { const uint16_t *s = src + (size_t)(y % sh) * sw; for (int x = 0; x < W; x++) d[x] = s[x % sw]; continue; }
        double y0 = fy0 + fh * y / H, y1 = fy0 + fh * (y + 1) / H;
        for (int x = 0; x < W; x++) {
            double x0 = fx0 + fw * x / W, x1 = fx0 + fw * (x + 1) / W;
            uint32_t r = 0, g = 0, b = 0, c = 0;
            for (int sy = 0; sy < 3; sy++) for (int sx = 0; sx < 3; sx++) {    /* 3 x 3 samples: smooth enough when shrinking */
                int px = LV_CLAMP(0, (int)(x0 + (x1 - x0) * (sx + 0.5) / 3), sw - 1), py = LV_CLAMP(0, (int)(y0 + (y1 - y0) * (sy + 0.5) / 3), sh - 1);
                uint16_t p = src[(size_t)py * sw + px];
                r += p >> 11; g += (p >> 5) & 63; b += p & 31; c++;
            }
            d[x] = (uint16_t)((r / c) << 11 | (g / c) << 5 | (b / c));
        }
    }
}
static bool pic_load(const char *path, int mode, char *err, size_t n)
{
    uint16_t *rgb = NULL;
    int w = 0, h = 0;
    if (!picio_decode(path, &rgb, &w, &h, err, n)) return false;
    lv_draw_buf_t *b = lv_draw_buf_create(PT(ui_screen_w()), PT(ui_screen_h()), LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
    if (!b) { free(rgb); snprintf(err, n, "There isn't enough memory for a desktop picture."); return false; }
    pic_compose(b, rgb, w, h, mode);
    free(rgb);
    if (s_desk) lv_obj_set_style_bg_image_src(s_desk, NULL, 0);
    if (s_pic) lv_draw_buf_destroy(s_pic);
    s_pic = b;
    return true;
}
static void pic_apply(void)
{
    if (!s_desk) return;
    if (!s_pic && !s_pic_tried) {                             /* the first time (or after a scale change): load it */
        s_pic_tried = true;
        char path[200], err[96];
        int mode;
        if (wm_desktop_picture(path, sizeof path, &mode) && !pic_load(path, mode, err, sizeof err)) s_pic = NULL;
    }
    if (!s_pic) return;
    lv_obj_set_style_bg_image_src(s_desk, s_pic, 0);
    lv_obj_set_style_bg_image_tiled(s_desk, false, 0);
    lv_obj_invalidate(s_desk);
}
bool wm_set_desktop_picture(const char *path, int mode, char *err, size_t n)
{
    char real[200];
    plat_path(DESK_PIC_FILE, real, sizeof real);
    if (!path || !path[0]) {                                  /* no picture: back to the pattern */
        remove(real);
        if (s_desk) lv_obj_set_style_bg_image_src(s_desk, NULL, 0);
        if (s_pic) { lv_draw_buf_destroy(s_pic); s_pic = NULL; }
        wm_set_wallpaper(s_wall);
        return true;
    }
    if (!pic_load(path, LV_CLAMP(0, mode, 2), err, n)) return false;
    FILE *f = fopen(real, "w");
    if (f) { fprintf(f, "%d\n%s\n", LV_CLAMP(0, mode, 2), path); fclose(f); }
    pic_apply();
    return true;
}

/* ---- init ----------------------------------------------------------------------------------- */
static void desktop_build(void)
{
    if (!s_stripe) {
        s_stripe = lv_draw_buf_create(STRIPE_W, STRIPE_H, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
        const uint16_t c[3] = { rgb565(0xfafafa), rgb565(0x8c8c8c), rgb565(C_FACE) };
        for (int y = 0; s_stripe && y < STRIPE_H; y++) {
            uint16_t *row = (uint16_t *)(s_stripe->data + (size_t)y * s_stripe->header.stride);
            for (int x = 0; x < STRIPE_W; x++) row[x] = c[y % 3];
        }
        if (s_stripe) lv_draw_buf_flush_cache(s_stripe, NULL);
    }
    lv_obj_t *scr = lv_screen_active();
    lv_obj_clean(scr);
    lv_obj_clean(lv_layer_top());
    lv_obj_clean(lv_layer_sys());
    memset(s_icon_objs, 0, sizeof s_icon_objs);
    s_desk = plain_px(scr, 0, 0, PT(ui_screen_w()), PT(ui_screen_h()), C_DESK);
    lv_obj_add_flag(s_desk, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_desk, on_desk, LV_EVENT_PRESSED, NULL);
    s_winlayer = NULL;
    desk_icons_build();
    desk_icons_layout();
    s_winlayer =plain_px(s_desk, 0, 0, PT(ui_screen_w()), PT(ui_screen_h()), 0);
    lv_obj_set_style_bg_opa(s_winlayer, LV_OPA_TRANSP, 0);
    s_tablayer = plain_px(s_desk, 0, 0, PT(ui_screen_w()), PT(ui_screen_h()), 0);
    lv_obj_set_style_bg_opa(s_tablayer, LV_OPA_TRANSP, 0);
    strip_build();
    for (int i = 0; i < 4; i++) {
        s_obar[i] = plain_px(lv_layer_top(), 0, 0, 2, 2, C_INK);
        lv_obj_remove_flag(s_obar[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(s_obar[i], LV_OBJ_FLAG_HIDDEN);
    }
    s_ol_on = false;
    wm__menubar_build();
    lock_build();
}

void wm_init(void)
{
    ui_set_scale(plat_setting_get("scale", UI_SCALE_2X));
    s_volume = plat_setting_get("volume", 60);
    desktop_build();
    static bool hooked;
    if (!hooked) {
        hooked = true;
        for (lv_indev_t *in = lv_indev_get_next(NULL); in; in = lv_indev_get_next(in))
            if (lv_indev_get_type(in) == LV_INDEV_TYPE_POINTER) lv_indev_add_event_cb(in, indev_pressed, LV_EVENT_PRESSED, NULL);
    }
}

void wm_rebuild(void)
{
    while (s_wins) {
        wm_win_t *w = s_wins;
        s_wins = w->next;
        if (w->cfg.on_close) w->cfg.on_close(w);
        lv_free(w);
    }
    wm__menus_reset();
    s_alert_blocker = NULL;
    s_alert_cb = NULL;
    s_cascade = 0;
    desktop_build();
}
