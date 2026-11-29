// Window manager: desktop, windows, menubar, pull-down menus, alerts, control strip,
// desktop icons, wallpaper, touch lock and shortcuts. Portable (LVGL + plat.h).
#include <stdio.h>
#include <string.h>
#include "t5desk/app.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/wm.h"

#define TB_PT     22      /* title bar */
#define BOX_PT    15      /* title-bar boxes */
#define FRAME_PT  4       /* face around the content */
#define INFO_PT   15      /* item-count strip */
#define MENU_PT   20      /* menubar */
#define STRIP_PT  14      /* control strip */
#define GROW_PT   12
#define MAX_SYS   16
#define MAX_ICONS 12
#define MENU_WINDOW 1000

#define MOD_CTRL  0x04

struct wm_win {
    lv_obj_t *obj, *tb, *title, *stripe_l, *stripe_r, *bclose, *bzoom, *bcoll, *info, *content, *grow;
    wm_win_cfg_t cfg;
    char title_s[64], info_s[96];
    int x, y, w, h;                 /* points, normal (unzoomed) geometry */
    bool collapsed, zoomed;
    wm_win_t *next;
};

static lv_obj_t *s_desk, *s_winlayer, *s_outline, *s_menubar, *s_menus_row, *s_clock, *s_appname, *s_lockbadge;
static lv_obj_t *s_strip, *s_strip_lock, *s_strip_vol, *s_strip_sd;
static lv_obj_t *s_pull_blocker, *s_alert_blocker, *s_lock_blocker, *s_lock_toast;
static wm_win_t *s_wins;
static int s_cascade;
static bool s_locked, s_strip_open = true;
static int s_volume = 60;

typedef struct { const char *label; void (*fn)(void *); void *arg; } sys_item_t;
static sys_item_t s_sys[MAX_SYS];
static int s_sys_n;
typedef struct { const char *label, *icon; void (*open)(void *); void *arg; } dicon_t;
static dicon_t s_icons[MAX_ICONS];
static int s_icons_n;

static wm_alert_cb_t s_alert_cb;
static void *s_alert_arg;
static int s_alert_default;

static void menubar_refresh(void);

/* ---- helpers ---------------------------------------------------------------------------- */
static lv_obj_t *plain_px(lv_obj_t *parent, int x, int y, int w, int h, uint32_t bg)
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

/* 1 x 3 pinstripe tile: highlight, shadow, face. */
static uint16_t s_stripe_px[3];
static lv_image_dsc_t s_stripe = {
    .header = { .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565, .w = 1, .h = 3, .stride = 2 },
    .data_size = sizeof s_stripe_px,
    .data = (const uint8_t *)s_stripe_px,
};
static uint16_t rgb565(uint32_t c) { return ((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x001F); }

static wm_win_t *win_of(lv_obj_t *o)
{
    while (o && lv_obj_get_parent(o) != s_winlayer) o = lv_obj_get_parent(o);
    if (!o) return NULL;
    for (wm_win_t *w = s_wins; w; w = w->next) if (w->obj == o) return w;
    return NULL;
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

static lv_obj_t *box_make(lv_obj_t *tb, int kind, lv_event_cb_t cb, wm_win_t *w)
{
    lv_obj_t *b = lv_obj_create(tb);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, PT(BOX_PT), PT(BOX_PT));
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_ext_click_area(b, PT(7));          /* about a 29 pt hit square */
    lv_obj_add_event_cb(b, box_draw, LV_EVENT_DRAW_MAIN, (void *)(intptr_t)kind);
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
            lv_obj_remove_flag(w->grow, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_pos(w->grow, inner - PT(GROW_PT), hh - 2 * l - PT(GROW_PT));
        }
    }
    if (w->cfg.on_resize && !w->collapsed) w->cfg.on_resize(w, PX2PT(cw), PX2PT(ch));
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
        lv_obj_t *o = lv_obj_get_child(s_winlayer, i);
        if (!lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return win_of(o);
    }
    return NULL;
}

void wm_focus(wm_win_t *w)
{
    if (!w) return;
    wm_win_t *was = wm_active();
    lv_obj_move_foreground(w->obj);
    for (wm_win_t *o = s_wins; o; o = o->next) win_set_active_look(o, o == w);
    if (was != w) menubar_refresh();
}

static void focus_top(void)
{
    wm_win_t *a = wm_active();
    for (wm_win_t *o = s_wins; o; o = o->next) win_set_active_look(o, o == a);
    menubar_refresh();
}

/* Any press inside a window brings it forward (indev-level, so contents needn't bubble). */
static void indev_pressed(lv_event_t *e)
{
    (void)e;
    wm_win_t *w = win_of(lv_indev_get_active_obj());
    if (w) wm_focus(w);
}

/* ---- dragging, resizing, double-tap ------------------------------------------------------- */
static lv_point_t s_grab, s_start;
static int s_ox, s_oy, s_ow, s_oh;
static wm_win_t *s_tap_w;
static uint32_t s_tap_ms;

static void outline_show(int x, int y, int w, int h)
{
    lv_obj_set_pos(s_outline, x, y);
    lv_obj_set_size(s_outline, w, h);
    lv_obj_remove_flag(s_outline, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_outline);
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
        if (lv_obj_has_flag(s_outline, LV_OBJ_FLAG_HIDDEN) && dx * dx + dy * dy < PT(4) * PT(4)) return;
        if (w->zoomed) return;
        int ny = LV_MAX(PT(MENU_PT), p.y - s_grab.y);
        outline_show(p.x - s_grab.x, ny, lv_obj_get_width(w->obj), lv_obj_get_height(w->obj));
    } else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        if (!lv_obj_has_flag(s_outline, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_add_flag(s_outline, LV_OBJ_FLAG_HIDDEN);
            int nx = PX2PT(lv_obj_get_x(s_outline)), ny = PX2PT(lv_obj_get_y(s_outline));
            nx = LV_CLAMP(40 - w->w, nx, ui_screen_w() - 40);       /* keep 40 pt of title bar reachable */
            ny = LV_CLAMP(MENU_PT, ny, ui_screen_h() - TB_PT);
            w->x = nx; w->y = ny;
            win_layout(w);
            s_tap_w = NULL;
            return;
        }
        if (c == LV_EVENT_RELEASED) {
            if (s_tap_w == w && lv_tick_elaps(s_tap_ms) < 400) { s_tap_w = NULL; wm_toggle_collapse(w); }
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
        if (w->zoomed) { w->zoomed = false; win_layout(w); }
        s_start = p;
        s_ox = lv_obj_get_x(w->obj); s_oy = lv_obj_get_y(w->obj);
        s_ow = lv_obj_get_width(w->obj); s_oh = lv_obj_get_height(w->obj);
    } else if (c == LV_EVENT_PRESSING) {
        int nw = LV_MAX(minw, s_ow + p.x - s_start.x), nh = LV_MAX(minh, s_oh + p.y - s_start.y);
        outline_show(s_ox, s_oy, nw, nh);
    } else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        if (lv_obj_has_flag(s_outline, LV_OBJ_FLAG_HIDDEN)) return;
        lv_obj_add_flag(s_outline, LV_OBJ_FLAG_HIDDEN);
        w->w = PX2PT(lv_obj_get_width(s_outline));
        w->h = PX2PT(lv_obj_get_height(s_outline));
        win_layout(w);
    }
}

static void on_close_box(lv_event_t *e) { wm_close(lv_event_get_user_data(e)); }
static void on_zoom_box(lv_event_t *e) { wm_toggle_zoom(lv_event_get_user_data(e)); }
static void on_coll_box(lv_event_t *e) { wm_toggle_collapse(lv_event_get_user_data(e)); }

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
    int sw = ui_screen_w(), sh = ui_screen_h();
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
    lv_obj_set_style_bg_image_src(w->stripe_l, &s_stripe, 0);
    lv_obj_set_style_bg_image_tiled(w->stripe_l, true, 0);
    lv_obj_set_style_bg_image_src(w->stripe_r, &s_stripe, 0);
    lv_obj_set_style_bg_image_tiled(w->stripe_r, true, 0);
    w->title = ui_label(w->tb, w->title_s, T5F_TITLE, C_INK);
    lv_label_set_long_mode(w->title, LV_LABEL_LONG_MODE_DOTS);
    w->bclose = box_make(w->tb, BOX_CLOSE, on_close_box, w);
    w->bzoom = box_make(w->tb, BOX_ZOOM, on_zoom_box, w);
    w->bcoll = box_make(w->tb, BOX_COLLAPSE, on_coll_box, w);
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
        lv_obj_set_ext_click_area(w->grow, PT(10));
        lv_obj_add_event_cb(w->grow, grow_draw, LV_EVENT_DRAW_MAIN, NULL);
        lv_obj_add_event_cb(w->grow, on_grow, LV_EVENT_ALL, w);
    }
    w->next = s_wins;
    s_wins = w;
    win_layout(w);
    if (w->grow) lv_obj_move_foreground(w->grow);
    wm_focus(w);
    menubar_refresh();
    plat_sound("open");
    return w;
}

lv_obj_t *wm_content(wm_win_t *w) { return w->content; }
void *wm_user(wm_win_t *w) { return w->cfg.user; }
void wm_content_size(wm_win_t *w, int *wp, int *hp)
{
    lv_obj_update_layout(w->content);
    if (wp) *wp = PX2PT(lv_obj_get_width(w->content));
    if (hp) *hp = PX2PT(lv_obj_get_height(w->content));
}
int wm_count(void) { int n = 0; for (wm_win_t *w = s_wins; w; w = w->next) n++; return n; }

void wm_set_title(wm_win_t *w, const char *t)
{
    snprintf(w->title_s, sizeof w->title_s, "%s", t);
    lv_label_set_text(w->title, w->title_s);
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
    lv_obj_delete(w->obj);
    lv_free(w);
    focus_top();
}

void wm_close(wm_win_t *w)
{
    if (!w || lv_obj_has_flag(w->obj, LV_OBJ_FLAG_HIDDEN)) return;
    lv_obj_add_flag(w->obj, LV_OBJ_FLAG_HIDDEN);
    plat_sound("close");
    lv_async_call(close_now, w);     /* never delete an object inside its own event */
}

void wm_toggle_collapse(wm_win_t *w)
{
    w->collapsed = !w->collapsed;
    plat_sound("collapse");
    win_layout(w);
}

void wm_toggle_zoom(wm_win_t *w)
{
    w->zoomed = !w->zoomed;
    w->collapsed = false;
    plat_sound("click");
    win_layout(w);
}

/* ---- pull-down menus ---------------------------------------------------------------------- */
typedef struct { void (*fn)(void *); void *arg; } call_t;
static call_t s_pending;

static void pull_close(void)
{
    if (s_pull_blocker) { lv_obj_delete(s_pull_blocker); s_pull_blocker = NULL; }
    if (!s_menus_row) return;
    uint32_t n = lv_obj_get_child_count(s_menus_row);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *t = lv_obj_get_child(s_menus_row, i);
        lv_obj_set_style_bg_opa(t, LV_OPA_TRANSP, 0);
        lv_obj_t *l = lv_obj_get_child(t, 0);
        if (l && lv_obj_check_type(l, &lv_label_class)) lv_obj_set_style_text_color(l, lv_color_hex(C_INK), 0);
    }
}

static void run_pending(void *p)
{
    (void)p;
    call_t c = s_pending;
    s_pending.fn = NULL;
    if (c.fn) c.fn(c.arg);
}

static void defer(void (*fn)(void *), void *arg)
{
    pull_close();
    plat_sound("click");
    s_pending.fn = fn;
    s_pending.arg = arg;
    lv_async_call(run_pending, NULL);
}

static void on_item(lv_event_t *e) { const wm_item_t *it = lv_event_get_user_data(e); defer(it->fn, it->arg); }
static void on_sys_item(lv_event_t *e) { sys_item_t *it = lv_event_get_user_data(e); defer(it->fn, it->arg); }
static void on_blocker(lv_event_t *e) { (void)e; pull_close(); }

static lv_obj_t *menu_row(lv_obj_t *menu, const char *label, const char *shortcut, bool disabled)
{
    lv_obj_t *r = lv_obj_create(menu);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(r, PT(12), 0);
    lv_obj_set_style_pad_ver(r, PT(2), 0);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_layout(r, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, PT(18), 0);
    lv_obj_t *l = ui_label(r, label, T5F_UI, disabled ? 0x9a9a9a : C_INK);
    if (shortcut && *shortcut) ui_label(r, shortcut, T5F_META, C_INK2);
    if (disabled) lv_obj_remove_flag(r, LV_OBJ_FLAG_CLICKABLE);
    else {
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(r, lv_color_hex(C_SEL), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_set_style_text_color(l, lv_color_hex(C_HI), LV_STATE_PRESSED);
    }
    return r;
}

static lv_obj_t *pull_open(lv_obj_t *title_obj)
{
    pull_close();
    s_pull_blocker = plain_px(lv_layer_top(), 0, 0, PT(ui_screen_w()), PT(ui_screen_h()), 0);
    lv_obj_set_style_bg_opa(s_pull_blocker, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s_pull_blocker, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_pull_blocker, on_blocker, LV_EVENT_PRESSED, NULL);
    lv_obj_set_style_bg_opa(title_obj, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(title_obj, lv_color_hex(C_SEL), 0);
    lv_obj_t *tl = lv_obj_get_child(title_obj, 0);
    if (tl && lv_obj_check_type(tl, &lv_label_class)) lv_obj_set_style_text_color(tl, lv_color_hex(C_HI), 0);
    lv_area_t a;
    lv_obj_get_coords(title_obj, &a);
    /* hard drop shadow, then the menu itself */
    lv_obj_t *shadow = plain_px(s_pull_blocker, a.x1 + PT(2), PT(MENU_PT) + PT(2), 10, 10, C_INK);
    lv_obj_set_style_bg_opa(shadow, LV_OPA_40, 0);
    lv_obj_t *m = lv_obj_create(s_pull_blocker);
    lv_obj_remove_style_all(m);
    lv_obj_set_style_bg_color(m, lv_color_hex(C_MENU), 0);
    lv_obj_set_style_bg_opa(m, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(m, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(m, ui_line(), 0);
    lv_obj_set_style_pad_ver(m, PT(3), 0);
    lv_obj_set_size(m, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_min_width(m, PT(150), 0);
    lv_obj_set_layout(m, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(m, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(m, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(m, LV_OBJ_FLAG_CLICKABLE);       /* taps between rows stay in the menu */
    lv_obj_set_pos(m, a.x1, PT(MENU_PT) - ui_hair());
    lv_obj_set_user_data(m, shadow);
    return m;
}

static void pull_finish(lv_obj_t *m)
{
    lv_obj_update_layout(m);
    lv_obj_t *shadow = lv_obj_get_user_data(m);
    lv_obj_set_size(shadow, lv_obj_get_width(m), lv_obj_get_height(m));
}

static void menu_sep(lv_obj_t *m)
{
    lv_obj_t *s = plain_px(m, 0, 0, 10, ui_hair(), 0xa0a0a0);
    lv_obj_set_width(s, LV_PCT(100));
    lv_obj_set_style_margin_ver(s, PT(2), 0);
}

/* Menus every window gets when it brings none of its own. */
static void act_close(void *a) { (void)a; wm_close(wm_active()); }
static void act_close_all(void *a) { (void)a; for (wm_win_t *w = s_wins; w; w = w->next) wm_close(w); }
static void act_zoom(void *a) { (void)a; if (wm_active()) wm_toggle_zoom(wm_active()); }
static void act_collapse(void *a) { (void)a; if (wm_active()) wm_toggle_collapse(wm_active()); }
static void act_lock(void *a) { (void)a; wm_set_touch_lock(true); }
static const wm_item_t DEF_FILE[] = { { "Close window", "Ctrl W", act_close, NULL, false },
                                      { "Close all windows", NULL, act_close_all, NULL, false } };
static const wm_item_t DEF_EDIT[] = { { "Undo", "Ctrl U", NULL, NULL, true }, { NULL, NULL, NULL, NULL, false },
                                      { "Cut", "Ctrl X", NULL, NULL, true }, { "Copy", "Ctrl C", NULL, NULL, true },
                                      { "Paste", "Ctrl V", NULL, NULL, true } };
static const wm_item_t DEF_VIEW[] = { { "Zoom window", "Ctrl Z", act_zoom, NULL, false },
                                      { "Collapse window", "Ctrl M", act_collapse, NULL, false },
                                      { NULL, NULL, NULL, NULL, false },
                                      { "Lock touch", "Ctrl L", act_lock, NULL, false } };
static const wm_menu_t DEF_MENUS[] = { { "File", DEF_FILE, 2 }, { "Edit", DEF_EDIT, 5 }, { "View", DEF_VIEW, 4 } };

static const wm_menu_t *menus_of(wm_win_t *w, int *n)
{
    if (w && w->cfg.menu_count) { *n = w->cfg.menu_count; return w->cfg.menus; }
    *n = 3;
    return DEF_MENUS;
}

static void on_window_item(lv_event_t *e)
{
    wm_win_t *w = lv_event_get_user_data(e);
    pull_close();
    plat_sound("click");
    for (wm_win_t *o = s_wins; o; o = o->next)
        if (o == w) { if (w->collapsed) wm_toggle_collapse(w); wm_focus(w); }
}

static void on_menu_title(lv_event_t *e)
{
    lv_obj_t *t = lv_event_get_current_target_obj(e);
    intptr_t idx = (intptr_t)lv_event_get_user_data(e);
    plat_sound("click");
    lv_obj_t *m = pull_open(t);
    wm_win_t *w = wm_active();
    if (idx < 0) {                      /* system menu */
        for (int i = 0; i < s_sys_n; i++) {
            lv_obj_t *r = menu_row(m, s_sys[i].label, NULL, false);
            lv_obj_add_event_cb(r, on_sys_item, LV_EVENT_CLICKED, &s_sys[i]);
        }
    } else if (idx == MENU_WINDOW) {
        int n = lv_obj_get_child_count(s_winlayer), shown = 0;
        for (int i = n - 1; i >= 0; i--) {
            wm_win_t *o = win_of(lv_obj_get_child(s_winlayer, i));
            if (!o || lv_obj_has_flag(o->obj, LV_OBJ_FLAG_HIDDEN)) continue;
            char b[80];
            snprintf(b, sizeof b, "%s%s", o == w ? "\xe2\x80\xa2 " : "   ", o->title_s);
            lv_obj_t *r = menu_row(m, b, NULL, false);
            lv_obj_add_event_cb(r, on_window_item, LV_EVENT_CLICKED, o);
            shown++;
        }
        if (!shown) menu_row(m, "No windows", NULL, true);
    } else {
        int nm;
        const wm_menu_t *menus = menus_of(w, &nm);
        if (idx < nm) {
            const wm_menu_t *mn = &menus[idx];
            for (int i = 0; i < mn->count; i++) {
                const wm_item_t *it = &mn->items[i];
                if (!it->label) { menu_sep(m); continue; }
                bool off = it->disabled || !it->fn;
                lv_obj_t *r = menu_row(m, it->label, it->shortcut, off);
                if (!off) lv_obj_add_event_cb(r, on_item, LV_EVENT_CLICKED, (void *)it);
            }
        }
    }
    pull_finish(m);
}

static lv_obj_t *menu_title(const char *text, intptr_t idx, bool logo)
{
    lv_obj_t *t = lv_obj_create(s_menus_row);
    lv_obj_remove_style_all(t);
    lv_obj_set_size(t, LV_SIZE_CONTENT, PT(MENU_PT) - ui_line());
    lv_obj_set_style_pad_hor(t, PT(7), 0);
    lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(t, LV_OBJ_FLAG_SCROLLABLE);
    if (logo) {
        lv_obj_set_width(t, PT(31));
        lv_obj_t *lg = wm_icon(t, "bench", 16);      /* Bench OS logo opens the system menu */
        lv_obj_remove_flag(lg, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_center(lg);
    } else {
        lv_obj_t *l = ui_label(t, text, T5F_UI, C_INK);
        lv_obj_center(l);
    }
    lv_obj_add_event_cb(t, on_menu_title, LV_EVENT_PRESSED, (void *)idx);
    return t;
}

static void menubar_refresh(void)
{
    if (!s_menus_row) return;
    lv_obj_clean(s_menus_row);
    menu_title(NULL, -1, true);
    wm_win_t *w = wm_active();
    int nm;
    const wm_menu_t *menus = menus_of(w, &nm);
    for (int i = 0; i < nm; i++) menu_title(menus[i].title, i, false);
    menu_title("Window", MENU_WINDOW, false);
    lv_label_set_text(s_appname, w && w->cfg.app_name ? w->cfg.app_name : "Desktop");
}

static void clock_tick(lv_timer_t *t)
{
    (void)t;
    if (!s_clock) return;
    char b[24];
    plat_time_text(b, sizeof b);
    lv_label_set_text(s_clock, b);
}

static void menubar_build(void)
{
    s_menubar = plain_px(lv_layer_top(), 0, 0, PT(ui_screen_w()), PT(MENU_PT), C_BAR);
    lv_obj_set_style_border_side(s_menubar, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(s_menubar, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(s_menubar, ui_line(), 0);
    lv_obj_add_flag(s_menubar, LV_OBJ_FLAG_CLICKABLE);
    s_menus_row = lv_obj_create(s_menubar);
    lv_obj_remove_style_all(s_menus_row);
    lv_obj_set_size(s_menus_row, LV_SIZE_CONTENT, PT(MENU_PT) - ui_line());
    lv_obj_set_layout(s_menus_row, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(s_menus_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_menus_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(s_menus_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_menus_row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *right = lv_obj_create(s_menubar);
    lv_obj_remove_style_all(right);
    lv_obj_set_size(right, LV_SIZE_CONTENT, PT(MENU_PT) - ui_line());
    lv_obj_align(right, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_set_layout(right, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(right, PT(10), 0);
    lv_obj_remove_flag(right, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(right, LV_OBJ_FLAG_CLICKABLE);
    s_lockbadge = ui_label(right, "\xe2\x96\xa0 touch locked", T5F_META, C_DOWN);
    lv_obj_add_flag(s_lockbadge, LV_OBJ_FLAG_HIDDEN);
    s_clock = ui_label(right, "--:--", T5F_UI, C_INK);
    lv_obj_t *app = lv_obj_create(right);
    lv_obj_remove_style_all(app);
    lv_obj_set_size(app, LV_SIZE_CONTENT, LV_PCT(100));
    lv_obj_set_style_bg_color(app, lv_color_hex(0xcfcfcf), 0);
    lv_obj_set_style_bg_opa(app, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(app, LV_BORDER_SIDE_LEFT, 0);
    lv_obj_set_style_border_color(app, lv_color_hex(C_SH), 0);
    lv_obj_set_style_border_width(app, ui_hair(), 0);
    lv_obj_set_style_pad_hor(app, PT(9), 0);
    lv_obj_remove_flag(app, LV_OBJ_FLAG_CLICKABLE);
    s_appname = ui_label(app, "Desktop", T5F_UI, C_INK);
    lv_obj_center(s_appname);
    static lv_timer_t *t;
    if (!t) t = lv_timer_create(clock_tick, 1000, NULL);
    clock_tick(NULL);
    menubar_refresh();
}

/* ---- alerts ------------------------------------------------------------------------------- */
static void alert_done(int idx)
{
    wm_alert_cb_t cb = s_alert_cb;
    void *arg = s_alert_arg;
    s_alert_cb = NULL;
    if (s_alert_blocker) { lv_obj_delete_async(s_alert_blocker); s_alert_blocker = NULL; }
    plat_sound("click");
    if (cb) cb(idx, arg);
}

static void on_alert_btn(lv_event_t *e) { alert_done((int)(intptr_t)lv_event_get_user_data(e)); }

static void caution_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    lv_draw_triangle_dsc_t t;
    lv_draw_triangle_dsc_init(&t);
    t.color = lv_color_hex(0xffd23f);
    t.p[0] = (lv_point_precise_t){ (a.x1 + a.x2) / 2, a.y1 };
    t.p[1] = (lv_point_precise_t){ a.x2, a.y2 };
    t.p[2] = (lv_point_precise_t){ a.x1, a.y2 };
    lv_draw_triangle(layer, &t);
    lv_draw_line_dsc_t l;
    lv_draw_line_dsc_init(&l);
    l.color = lv_color_hex(C_INK);
    l.width = ui_line();
    l.p1 = t.p[0]; l.p2 = t.p[1]; lv_draw_line(layer, &l);
    l.p1 = t.p[1]; l.p2 = t.p[2]; lv_draw_line(layer, &l);
    l.p1 = t.p[2]; l.p2 = t.p[0]; lv_draw_line(layer, &l);
    int cx = (a.x1 + a.x2) / 2, h = a.y2 - a.y1;
    l.width = PT(3);
    l.p1 = (lv_point_precise_t){ cx, a.y1 + h * 35 / 100 };
    l.p2 = (lv_point_precise_t){ cx, a.y1 + h * 66 / 100 };
    lv_draw_line(layer, &l);
    l.p1 = (lv_point_precise_t){ cx, a.y1 + h * 79 / 100 };
    l.p2 = (lv_point_precise_t){ cx, a.y1 + h * 84 / 100 };
    lv_draw_line(layer, &l);
}

void wm_alert(const char *title, const char *message, const char *const *buttons, int count, int def,
              wm_alert_cb_t cb, void *arg)
{
    pull_close();
    if (s_alert_blocker) lv_obj_delete(s_alert_blocker);
    s_alert_cb = cb; s_alert_arg = arg; s_alert_default = def;
    s_alert_blocker = plain_px(lv_layer_top(), 0, 0, PT(ui_screen_w()), PT(ui_screen_h()), 0);
    lv_obj_set_style_bg_opa(s_alert_blocker, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s_alert_blocker, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *box = lv_obj_create(s_alert_blocker);
    lv_obj_remove_style_all(box);
    lv_obj_set_style_bg_color(box, lv_color_hex(C_FACE), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    ui_frame(box, C_INK);
    ui_bevel(box, false);
    lv_obj_set_width(box, PT(LV_MIN(320, ui_screen_w() - 40)));
    lv_obj_set_height(box, LV_SIZE_CONTENT);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    ui_flex(box, LV_FLEX_FLOW_ROW, 12, 12);
    lv_obj_t *icon = ui_box(box, 0, 0, 32, 30, C_FACE);
    lv_obj_set_style_bg_opa(icon, LV_OPA_TRANSP, 0);
    lv_obj_add_event_cb(icon, caution_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_t *col = lv_obj_create(box);
    lv_obj_remove_style_all(col);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    ui_flex(col, LV_FLEX_FLOW_COLUMN, 6, 0);
    lv_obj_remove_flag(col, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *t = ui_label(col, title, T5F_TITLE, C_INK);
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
    ui_flex(row, LV_FLEX_FLOW_ROW, 14, 4);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);
    for (int i = 0; i < count; i++) ui_button(row, buttons[i], i == def, on_alert_btn, (void *)(intptr_t)i);
    lv_obj_update_layout(box);
    lv_obj_center(box);
    plat_sound("alert");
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

void wm_set_touch_lock(bool on)
{
    s_locked = on;
    if (on) {
        lv_obj_remove_flag(s_lock_blocker, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_lockbadge, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_lock_blocker, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_lockbadge, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_lock_toast, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_strip_lock) lv_label_set_text(lv_obj_get_child(s_strip_lock, 0), on ? "touch lock on" : "touch lock off");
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

/* ---- control strip ------------------------------------------------------------------------ */
static void sd_tick(lv_timer_t *t)
{
    (void)t;
    if (!s_strip_sd) return;
    uint64_t tot, fr;
    char b[40];
    if (plat_volume_space("/sd", &tot, &fr)) snprintf(b, sizeof b, "sd %.1f gb free", fr / 1e9);
    else snprintf(b, sizeof b, "no sd card");
    lv_label_set_text(lv_obj_get_child(s_strip_sd, 0), b);
}

static void vol_label(void)
{
    char b[16];
    snprintf(b, sizeof b, s_volume ? "vol %d" : "muted", s_volume);
    lv_label_set_text(lv_obj_get_child(s_strip_vol, 0), b);
}
static void on_strip_lock(lv_event_t *e) { (void)e; wm_set_touch_lock(!s_locked); }
static void on_strip_vol(lv_event_t *e)
{
    (void)e;
    static const int steps[] = { 0, 30, 60, 100 };
    int i = 0;
    while (i < 4 && steps[i] < s_volume) i++;
    s_volume = steps[(i + 1) % 4];
    plat_set_volume(s_volume);
    plat_setting_set("volume", s_volume);
    vol_label();
    plat_sound("click");
}
static void strip_layout(void)
{
    uint32_t n = lv_obj_get_child_count(s_strip);
    for (uint32_t i = 1; i < n; i++) {
        lv_obj_t *c = lv_obj_get_child(s_strip, i);
        if (s_strip_open) lv_obj_remove_flag(c, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
    }
}
static void on_strip_tab(lv_event_t *e) { (void)e; s_strip_open = !s_strip_open; strip_layout(); plat_sound("collapse"); }

static lv_obj_t *strip_seg(const char *text, lv_event_cb_t cb)
{
    lv_obj_t *s = lv_obj_create(s_strip);
    lv_obj_remove_style_all(s);
    lv_obj_set_size(s, LV_SIZE_CONTENT, LV_PCT(100));
    lv_obj_set_style_pad_hor(s, PT(8), 0);
    lv_obj_set_style_border_side(s, LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_set_style_border_color(s, lv_color_hex(C_SH), 0);
    lv_obj_set_style_border_width(s, ui_hair(), 0);
    lv_obj_remove_flag(s, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *l = ui_label(s, text, T5F_META, C_INK);
    lv_obj_center(l);
    if (cb) {
        lv_obj_add_flag(s, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(s, lv_color_hex(C_SH), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_add_event_cb(s, cb, LV_EVENT_CLICKED, NULL);
    } else lv_obj_remove_flag(s, LV_OBJ_FLAG_CLICKABLE);
    return s;
}

static void strip_build(void)
{
    s_strip = plain_px(s_desk, 0, 0, 10, PT(STRIP_PT), 0xd6d6d6);
    lv_obj_set_size(s_strip, LV_SIZE_CONTENT, PT(STRIP_PT));
    lv_obj_align(s_strip, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_border_color(s_strip, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(s_strip, ui_line(), 0);
    lv_obj_set_style_border_side(s_strip, LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_set_layout(s_strip, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(s_strip, LV_FLEX_FLOW_ROW);
    strip_seg("<>", on_strip_tab);
    s_strip_lock = strip_seg(s_locked ? "touch lock on" : "touch lock off", on_strip_lock);
    s_strip_vol = strip_seg("vol", on_strip_vol);
    vol_label();
    s_strip_sd = strip_seg("sd", NULL);
    sd_tick(NULL);
    static lv_timer_t *t;
    if (!t) t = lv_timer_create(sd_tick, 10000, NULL);
}

/* ---- desktop icons ------------------------------------------------------------------------ */
static uint32_t s_icon_tap_ms;
static int s_icon_tap = -1;
static lv_obj_t *s_icon_objs[MAX_ICONS];

static void on_dicon(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    for (int k = 0; k < s_icons_n; k++) {
        if (!s_icon_objs[k]) continue;
        lv_obj_t *lab = lv_obj_get_child(s_icon_objs[k], 1);
        bool sel = k == i;
        lv_obj_set_style_bg_color(lab, lv_color_hex(sel ? C_INK : C_HI), 0);
        lv_obj_set_style_text_color(lab, lv_color_hex(sel ? C_HI : C_INK), 0);
    }
    if (s_icon_tap == i && lv_tick_elaps(s_icon_tap_ms) < 450) {
        s_icon_tap = -1;
        if (s_icons[i].open) s_icons[i].open(s_icons[i].arg);
    } else { s_icon_tap = i; s_icon_tap_ms = lv_tick_get(); }
}

static void desk_icons_build(void)
{
    int y = MENU_PT + 8, x = ui_screen_w() - 78;
    for (int i = 0; i < s_icons_n; i++) {
        bool trash = !strcmp(s_icons[i].icon, "trash");
        int iy = trash ? ui_screen_h() - 58 : y;
        lv_obj_t *c = lv_obj_create(s_desk);
        lv_obj_remove_style_all(c);
        lv_obj_set_pos(c, PT(x), PT(iy));
        lv_obj_set_size(c, PT(76), LV_SIZE_CONTENT);
        lv_obj_set_layout(c, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(c, PT(2), 0);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(c, on_dicon, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *ic = wm_icon(c, s_icons[i].icon, 32);
        lv_obj_remove_flag(ic, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t *lab = ui_label(c, s_icons[i].label, T5F_META, C_INK);
        lv_obj_set_style_bg_color(lab, lv_color_hex(C_HI), 0);
        lv_obj_set_style_bg_opa(lab, LV_OPA_COVER, 0);
        lv_obj_set_style_pad_hor(lab, PT(2), 0);
        s_icon_objs[i] = c;
        if (!trash) y += 54;
    }
}

void wm_desktop_icon(const char *label, const char *icon, void (*open)(void *), void *arg)
{
    if (s_icons_n < MAX_ICONS) s_icons[s_icons_n++] = (dicon_t){ label, icon, open, arg };
}

void wm_add_system_item(const char *label, void (*fn)(void *), void *arg)
{
    if (s_sys_n < MAX_SYS) s_sys[s_sys_n++] = (sys_item_t){ label, fn, arg };
}

/* ---- keys ----------------------------------------------------------------------------------- */
static void cycle_windows(void)
{
    int n = lv_obj_get_child_count(s_winlayer);
    if (n < 2) return;
    wm_focus(win_of(lv_obj_get_child(s_winlayer, 0)));
}

bool wm_key(uint32_t key, uint8_t mods)
{
    bool ctrl = mods & MOD_CTRL;
    if (ctrl && (key == 'l' || key == 'L')) { wm_set_touch_lock(!s_locked); return true; }
    if (s_alert_blocker) {
        if (key == LV_KEY_ENTER) alert_done(s_alert_default);
        else if (key == LV_KEY_ESC) alert_done(0);
        return true;
    }
    if (s_pull_blocker) { if (key == LV_KEY_ESC) pull_close(); return true; }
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
static uint16_t s_tile_px[8 * 8];
static lv_image_dsc_t s_tile = {
    .header = { .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565, .w = 8, .h = 8, .stride = 16 },
    .data_size = sizeof s_tile_px,
    .data = (const uint8_t *)s_tile_px,
};
static int s_wall;
int wm_wallpaper(void) { return s_wall; }
void wm_set_wallpaper(int idx)
{
    static const uint32_t base[] = { 0x34428e, 0x5d64b8, 0x55575e, 0x3d6f73 };
    if (idx < 0 || idx > 3) idx = 0;
    s_wall = idx;
    uint32_t b = base[idx];
    uint16_t c0 = rgb565(b), hi = rgb565(b + 0x0e0e0e), lo = rgb565(b - 0x0a0a0a);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            uint16_t v = c0;
            if (idx == 1) v = (x == 1 && y == 1) ? hi : (x == 5 && y == 5) ? lo : c0;   /* weave dots */
            else if (idx == 2) v = ((x + y) % 4 == 0) ? hi : c0;                         /* diagonal */
            else if (idx == 3) v = (x == 0 || y == 0) ? hi : c0;                         /* bench grid */
            s_tile_px[y * 8 + x] = v;
        }
    lv_obj_set_style_bg_color(s_desk, lv_color_hex(b), 0);
    if (idx == 0) lv_obj_set_style_bg_image_src(s_desk, NULL, 0);
    else {
        lv_obj_set_style_bg_image_src(s_desk, &s_tile, 0);
        lv_obj_set_style_bg_image_tiled(s_desk, true, 0);
    }
    lv_obj_invalidate(s_desk);
}

/* ---- init ----------------------------------------------------------------------------------- */
static void desktop_build(void)
{
    s_stripe_px[0] = rgb565(0xfafafa);
    s_stripe_px[1] = rgb565(0x8c8c8c);
    s_stripe_px[2] = rgb565(C_FACE);
    lv_obj_t *scr = lv_screen_active();
    lv_obj_clean(scr);
    lv_obj_clean(lv_layer_top());
    lv_obj_clean(lv_layer_sys());
    memset(s_icon_objs, 0, sizeof s_icon_objs);
    s_desk = plain_px(scr, 0, 0, PT(ui_screen_w()), PT(ui_screen_h()), C_DESK);
    lv_obj_add_flag(s_desk, LV_OBJ_FLAG_CLICKABLE);
    desk_icons_build();
    s_winlayer = plain_px(s_desk, 0, 0, PT(ui_screen_w()), PT(ui_screen_h()), 0);
    lv_obj_set_style_bg_opa(s_winlayer, LV_OPA_TRANSP, 0);
    strip_build();
    s_outline = plain_px(lv_layer_top(), 0, 0, 10, 10, 0);
    lv_obj_set_style_bg_opa(s_outline, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(s_outline, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(s_outline, ui_line(), 0);
    lv_obj_add_flag(s_outline, LV_OBJ_FLAG_HIDDEN);
    menubar_build();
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
    s_pull_blocker = s_alert_blocker = NULL;
    s_alert_cb = NULL;
    s_cascade = 0;
    desktop_build();
}
