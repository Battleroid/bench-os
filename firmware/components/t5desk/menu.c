// Menus: the menubar (system menu, the active window's menus, Window, Help, and the
// Application menu on the right), pop-up and contextual menus, and balloon help.
// Menus are sticky (tap a title, tap an item) and also press-slide-release; items can carry
// icons, check marks, color swatches, shortcuts and one level of submenus. Portable.
#include <stdio.h>
#include <string.h>
#include "t5desk/app.h"
#include "t5desk/lrt.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"
#include "wm_priv.h"

#define MAXLV 3
#define MAXIT 48
#define ROW_PT 21
#define MENU_WINDOW 1000
#define MENU_HELP   1001
#define MENU_APP    1002
#define MENU_SYS    (-1)
#define IDLE_MS     15000

typedef struct {
    lv_obj_t *panel, *shadow;
    wm_item_t it[MAXIT];
    char lab[MAXIT][56];
    lv_obj_t *row[MAXIT];
    lv_obj_t *up, *dn;               /* scroll arrows, for a menu taller than the screen */
    int n, hl, parent_row, scroll, max_scroll;
    bool icons;
} level_t;

static level_t *L;                  /* MAXLV levels, PSRAM, made on first use */
static int s_depth;
static lv_obj_t *s_blocker, *s_title, *s_anchor;
static intptr_t s_title_idx;
static void (*s_pick)(int, void *);
static void *s_pick_arg;
static bool s_from_menu, s_moved;
static lv_point_t s_p0;
static uint32_t s_t0;
static lv_timer_t *s_idle;

static lv_obj_t *s_menubar, *s_menus_row, *s_clock, *s_lockbadge, *s_app_title, *s_app_icon, *s_app_label;
static bool s_balloons;

static void menus_close(bool canceled);

/* ---- system menu contents (set by the desktop) ----------------------------------------- */
#define MAX_SYS 24
static wm_item_t s_sys[MAX_SYS];
static int s_sys_n;
void wm_add_system_item(const char *label, void (*fn)(void *), void *arg)
{
    if (s_sys_n < MAX_SYS) s_sys[s_sys_n++] = (wm_item_t){ .label = label, .fn = fn, .arg = arg };
}
void wm_set_system_menu(const wm_item_t *items, int n)
{
    s_sys_n = LV_MIN(n, MAX_SYS);
    memcpy(s_sys, items, sizeof(wm_item_t) * s_sys_n);
}

/* ---- rows ------------------------------------------------------------------------------- */
static void row_paint(level_t *lv, int i, bool on)
{
    lv_obj_t *r = lv->row[i];
    if (!r) return;
    lv_obj_set_style_bg_opa(r, on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    uint32_t n = lv_obj_get_child_count(r);
    bool off = lv->it[i].disabled || (!lv->it[i].fn && !lv->it[i].sub && !s_pick);
    for (uint32_t k = 0; k < n; k++) {
        lv_obj_t *c = lv_obj_get_child(r, k);
        if (lv_obj_check_type(c, &lv_image_class) || lv_obj_get_style_bg_opa(c, 0) == LV_OPA_COVER) continue;  /* icons, swatches */
        lv_obj_set_style_text_color(c, lv_color_hex(on ? C_HI : off ? 0x9a9a9a : C_INK), 0);
    }
}

static bool item_live(const level_t *lv, int i)
{
    const wm_item_t *it = &lv->it[i];
    return it->label && !it->disabled && (it->fn || it->sub || s_pick);
}

static lv_obj_t *build_row(level_t *lv, int i)
{
    const wm_item_t *it = &lv->it[i];
    lv_obj_t *m = lv->panel;
    if (!it->label) {
        lv_obj_t *s = wm__plain(m, 0, 0, 10, ui_hair(), 0xa8a8a8);
        lv_obj_set_width(s, LV_PCT(100));
        lv_obj_set_style_margin_ver(s, PT(3), 0);
        lv_obj_set_style_border_side(s, LV_BORDER_SIDE_BOTTOM, 0);
        return NULL;
    }
    lv_obj_t *r = wm__plain(m, 0, 0, 10, PT(ROW_PT), C_SEL);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, 0);
    lv_obj_set_width(r, LV_SIZE_CONTENT);      /* measured, then stretched to the widest row */
    lv_obj_set_layout(r, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_left(r, PT(4), 0);
    lv_obj_set_style_pad_right(r, PT(10), 0);
    lv_obj_set_style_pad_column(r, PT(5), 0);
    bool off = !item_live(lv, i);
    uint32_t ink = off ? 0x9a9a9a : C_INK;
    /* left gutter: a check mark, or the item's icon in menus that have icons */
    if (lv->icons) {
        lv_obj_t *g = wm__plain(r, 0, 0, PT(18), PT(18), 0);
        lv_obj_set_style_bg_opa(g, LV_OPA_TRANSP, 0);
        if (it->icon) { lv_obj_t *ic = wm_icon(g, it->icon, 16); lv_obj_remove_flag(ic, LV_OBJ_FLAG_CLICKABLE); lv_obj_center(ic); }
    } else {
        lv_obj_t *g = ui_glyph(r, it->checked ? UI_GLYPH_CHECK : -1, 11, 11);
        lv_obj_set_style_text_color(g, lv_color_hex(ink), 0);
    }
    if (it->swatch) {
        lv_obj_t *sw = wm__plain(r, 0, 0, PT(18), PT(10), it->swatch & 0xffffff);
        lv_obj_set_style_border_color(sw, lv_color_hex(C_INK), 0);
        lv_obj_set_style_border_width(sw, ui_hair(), 0);
    }
    lv_obj_t *l = ui_label(r, lv->lab[i], T5F_UI, ink);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_t *gap = wm__plain(r, 0, 0, PT(14), 1, 0);     /* pushes the shortcut or arrow right */
    lv_obj_set_style_bg_opa(gap, LV_OPA_TRANSP, 0);
    lv_obj_set_flex_grow(gap, 1);
    if (it->sub) {
        lv_obj_t *g = ui_glyph(r, UI_GLYPH_RIGHT, 8, 10);
        lv_obj_set_style_text_color(g, lv_color_hex(ink), 0);
    } else if (it->shortcut && *it->shortcut) ui_label(r, it->shortcut, T5F_META, off ? 0x9a9a9a : C_INK2);
    else if (it->checked && lv->icons) {                  /* icon menus: the check sits at the right */
        lv_obj_t *g = ui_glyph(r, UI_GLYPH_CHECK, 11, 11);
        lv_obj_set_style_text_color(g, lv_color_hex(ink), 0);
    }
    return r;
}

/* ---- scrolling: a menu taller than the screen shows an arrow at the end that has more; holding
 * a finger on the arrow scrolls that way, a row at a time to start and then smoothly ------------ */
static lv_timer_t *s_scroll_t;
static int s_scroll_d = -1, s_scroll_dir;
static bool s_scrolled;              /* this press scrolled: letting go picks nothing (a row may now be under the finger) */
static void level_close_from(int d);

static void scroll_stop(void)
{
    if (s_scroll_t) { lv_timer_delete(s_scroll_t); s_scroll_t = NULL; }
    s_scroll_d = -1;
    s_scroll_dir = 0;
}
static void arrows_show(level_t *lv)
{
    if (lv->up) lv_obj_set_hidden(lv->up, lv->scroll <= 0);
    if (lv->dn) lv_obj_set_hidden(lv->dn, lv->scroll >= lv->max_scroll);
}
/* Scrolls level d by px (positive shows rows further down). From the arrows (user), the
 * highlight and any submenu go, since the rows move under the finger. */
static bool scroll_by(int d, int px, bool user)
{
    level_t *lv = &L[d];
    int to = LV_CLAMP(0, lv->scroll + px, lv->max_scroll);
    if (to == lv->scroll) return false;
    lv_obj_scroll_by(lv->panel, 0, lv->scroll - to, LV_ANIM_OFF);
    lv->scroll = to;
    arrows_show(lv);
    if (user) {
        level_close_from(d + 1);
        if (lv->hl >= 0) { row_paint(lv, lv->hl, false); lv->hl = -1; }
    }
    return true;
}
static void scroll_tick(lv_timer_t *t)
{
    (void)t;
    if (s_scroll_d < 0 || s_scroll_d >= s_depth || !scroll_by(s_scroll_d, s_scroll_dir * PT(5), true)) scroll_stop();
}
/* which arrow of level d is under p: -1 up, 1 down, 0 neither */
static int arrow_at(const level_t *lv, lv_point_t p)
{
    lv_obj_t *a[2] = { lv->up, lv->dn };
    for (int k = 0; k < 2; k++) {
        if (!a[k] || lv_obj_is_hidden(a[k])) continue;
        lv_area_t r;
        lv_obj_get_coords(a[k], &r);
        if (p.x >= r.x1 && p.x <= r.x2 && p.y >= r.y1 && p.y <= r.y2) return k ? 1 : -1;
    }
    return 0;
}
/* the finger is at p: scroll while it's on an arrow */
static void scroll_hover(lv_point_t p)
{
    for (int d = s_depth - 1; d >= 0; d--) {
        lv_area_t a;
        lv_obj_get_coords(L[d].panel, &a);
        if (p.x < a.x1 || p.x > a.x2 || p.y < a.y1 || p.y > a.y2) continue;
        int dir = arrow_at(&L[d], p);
        if (!dir) break;
        if (s_scroll_d == d && s_scroll_dir == dir) return;
        scroll_stop();
        s_scroll_d = d;
        s_scroll_dir = dir;
        s_scrolled = true;
        scroll_by(d, dir * PT(ROW_PT), true);          /* a tap moves a row */
        s_scroll_t = lv_timer_create(scroll_tick, 40, NULL);
        return;
    }
    scroll_stop();
}
/* keeps row i of level d clear of the arrows (keyboard, a pop-up's current item, dragging) */
static void scroll_into_view(int d, int i)
{
    level_t *lv = &L[d];
    if (!lv->max_scroll || !lv->row[i]) return;
    for (int k = 0; k < 2; k++) {                       /* twice: an arrow may appear or go */
        lv_area_t pa, r;
        lv_obj_get_coords(lv->panel, &pa);
        lv_obj_get_coords(lv->row[i], &r);
        int top = pa.y1 + ui_line() + PT(3) + (lv->scroll > 0 ? PT(ROW_PT) : 0);
        int bot = pa.y2 - ui_line() - PT(3) - (lv->scroll < lv->max_scroll ? PT(ROW_PT) : 0);
        if (r.y1 < top) scroll_by(d, r.y1 - top, false);
        else if (r.y2 > bot) scroll_by(d, r.y2 - bot, false);
        else break;
    }
}
static lv_obj_t *arrow_make(lv_obj_t *panel, bool up)
{
    lv_obj_t *a = wm__plain(panel, 0, 0, 10, PT(ROW_PT) + PT(3), C_MENU);
    lv_obj_set_floating(a, true);                       /* stays put while the rows scroll */
    lv_obj_set_width(a, LV_PCT(100));
    lv_obj_align(a, up ? LV_ALIGN_TOP_MID : LV_ALIGN_BOTTOM_MID, 0, up ? -PT(3) : PT(3));
    lv_obj_t *g = ui_glyph(a, up ? UI_GLYPH_UP : UI_GLYPH_DOWN, 11, 11);
    lv_obj_set_style_text_color(g, lv_color_hex(C_INK), 0);
    lv_obj_center(g);
    return a;
}

static void level_close_from(int d)
{
    if (s_scroll_d >= d) scroll_stop();
    for (int k = s_depth - 1; k >= d; k--) {
        if (L[k].panel) { lv_obj_delete(L[k].panel); L[k].panel = NULL; }
        if (L[k].shadow) { lv_obj_delete(L[k].shadow); L[k].shadow = NULL; }
        L[k].up = L[k].dn = NULL;                       /* went with the panel */
    }
    if (d < s_depth) s_depth = d;
}

static void blocker_event(lv_event_t *e);
static void ensure_blocker(void)
{
    if (s_blocker) return;
    s_blocker = wm__plain(lv_layer_top(), 0, 0, PT(ui_screen_w()), PT(ui_screen_h()), 0);
    lv_obj_set_style_bg_opa(s_blocker, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s_blocker, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_blocker, blocker_event, LV_EVENT_ALL, NULL);
}

static void idle_fire(lv_timer_t *t) { (void)t; s_idle = NULL; menus_close(true); }
static void idle_kick(void)
{
    if (s_idle) lv_timer_reset(s_idle);
    else { s_idle = lv_timer_create(idle_fire, IDLE_MS, NULL); lv_timer_set_repeat_count(s_idle, 1); }
}

/* Builds level d at (x, y) px; returns the panel. */
static lv_obj_t *level_open(int d, const wm_item_t *items, int n, int x, int y, int min_w_px)
{
    if (!L) { L = plat_realloc(NULL, sizeof(level_t) * MAXLV); memset(L, 0, sizeof(level_t) * MAXLV); }
    level_close_from(d);
    ensure_blocker();
    level_t *lv = &L[d];
    lv->n = LV_MIN(n, MAXIT);
    lv->hl = -1;
    lv->icons = false;
    for (int i = 0; i < lv->n; i++) {
        lv->it[i] = items[i];
        if (items[i].label) { snprintf(lv->lab[i], sizeof lv->lab[i], "%s", items[i].label); lv->it[i].label = lv->lab[i]; }
        if (items[i].icon) lv->icons = true;
        lv->row[i] = NULL;
    }
    lv->shadow = wm__plain(s_blocker, 0, 0, 10, 10, C_INK);
    lv_obj_set_style_bg_opa(lv->shadow, LV_OPA_40, 0);
    lv_obj_t *m = lv_obj_create(s_blocker);
    lv_obj_remove_style_all(m);
    lv_obj_set_style_bg_color(m, lv_color_hex(C_MENU), 0);
    lv_obj_set_style_bg_opa(m, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(m, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(m, ui_line(), 0);
    lv_obj_set_style_pad_ver(m, PT(3), 0);
    lv_obj_set_size(m, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_min_width(m, LV_MAX(PT(130), min_w_px), 0);
    lv_obj_set_layout(m, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(m, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(m, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(m, LV_OBJ_FLAG_CLICKABLE);
    lv->panel = m;
    for (int i = 0; i < lv->n; i++) lv->row[i] = build_row(lv, i);
    lv_obj_update_layout(m);
    int widest = 0;
    for (int i = 0; i < lv->n; i++) if (lv->row[i]) widest = LV_MAX(widest, lv_obj_get_width(lv->row[i]));
    lv_obj_set_width(m, LV_MAX(LV_MAX(PT(130), min_w_px), widest + 2 * ui_line()));
    for (int i = 0; i < lv->n; i++) if (lv->row[i]) lv_obj_set_width(lv->row[i], LV_PCT(100));
    lv_obj_update_layout(m);
    int w = lv_obj_get_width(m), h = lv_obj_get_height(m), sw = PT(ui_screen_w()), sh = PT(ui_screen_h());
    int room = sh - PT(2) - (PT(MENU_PT) - ui_hair());
    lv->scroll = lv->max_scroll = 0;
    lv->up = lv->dn = NULL;
    if (h > room) {                                     /* taller than the screen: it scrolls */
        lv->max_scroll = h - room;
        h = room;
        lv_obj_set_height(m, h);
        lv->up = arrow_make(m, true);
        lv->dn = arrow_make(m, false);
        lv_obj_update_layout(m);
        arrows_show(lv);
    }
    if (x + w > sw - PT(2)) x = sw - w - PT(2);
    if (x < 0) x = 0;
    if (y + h > sh - PT(2)) y = sh - h - PT(2);
    if (y < PT(MENU_PT) - ui_hair()) y = PT(MENU_PT) - ui_hair();
    lv_obj_set_pos(m, x, y);
    lv_obj_set_pos(lv->shadow, x + PT(3), y + PT(3));
    lv_obj_set_size(lv->shadow, w, h);
    lv_obj_update_layout(m);           /* coordinates are read right after this */
    s_depth = d + 1;
    idle_kick();
    return m;
}

static void set_hl(int d, int i)
{
    level_t *lv = &L[d];
    if (lv->hl == i) return;
    if (lv->hl >= 0) row_paint(lv, lv->hl, false);
    lv->hl = i;
    if (i >= 0) {
        scroll_into_view(d, i);
        row_paint(lv, i, true);
        plat_sound("menu");
    }
    /* submenu follows the highlight */
    if (i >= 0 && lv->it[i].sub) {
        if (s_depth > d + 1 && L[d + 1].parent_row == i) return;
        lv_area_t a;
        lv_obj_get_coords(lv->row[i], &a);
        lv_area_t pa;
        lv_obj_get_coords(lv->panel, &pa);
        const wm_menu_t *sub = lv->it[i].sub;
        if (d + 1 < MAXLV) {
            lv_obj_t *m = level_open(d + 1, sub->items, sub->count, pa.x2 - PT(3), a.y1 - PT(3), 0);
            L[d + 1].parent_row = i;
            lv_area_t ma;
            lv_obj_get_coords(m, &ma);
            if (ma.x1 < pa.x2 - PT(6)) {          /* no room on the right: open on the left */
                int w = ma.x2 - ma.x1 + 1;
                lv_obj_set_x(m, LV_MAX(0, pa.x1 - w + PT(3)));
                lv_obj_set_x(L[d + 1].shadow, LV_MAX(0, pa.x1 - w + PT(3)) + PT(3));
            }
        }
    } else level_close_from(d + 1);
}

static bool hit(lv_point_t p, int *d_out, int *i_out)
{
    for (int d = s_depth - 1; d >= 0; d--) {
        lv_area_t a;
        lv_obj_get_coords(L[d].panel, &a);
        if (p.x < a.x1 || p.x > a.x2 || p.y < a.y1 || p.y > a.y2) continue;
        *d_out = d;
        *i_out = -1;
        if (arrow_at(&L[d], p)) return true;          /* the rows under an arrow are out of reach */
        for (int i = 0; i < L[d].n; i++) {
            if (!L[d].row[i]) continue;
            lv_area_t r;
            lv_obj_get_coords(L[d].row[i], &r);
            if (p.y >= r.y1 && p.y <= r.y2) { if (item_live(&L[d], i)) *i_out = i; break; }
        }
        return true;
    }
    return false;
}

/* ---- running an item ---------------------------------------------------------------------- */
static struct { void (*fn)(void *); void *arg; } s_pending;
static void run_pending(void *p) { (void)p; void (*fn)(void *) = s_pending.fn; void *a = s_pending.arg; s_pending.fn = NULL; if (fn) fn(a); }

static void activate(int d, int i)
{
    wm_item_t it = L[d].it[i];
    void (*pick)(int, void *) = s_pick;
    void *pa = s_pick_arg;
    s_pick = NULL;                         /* not a cancel */
    menus_close(false);
    plat_sound("click");
    if (pick && d == 0) { pick(i, pa); return; }
    if (it.fn) { s_pending.fn = it.fn; s_pending.arg = it.arg; lv_async_call(run_pending, NULL); }
}

static void menus_close(bool canceled)
{
    void (*pick)(int, void *) = s_pick;
    void *pa = s_pick_arg;
    s_pick = NULL;
    s_anchor = NULL;
    level_close_from(0);
    if (s_blocker) { lv_obj_delete(s_blocker); s_blocker = NULL; }
    if (s_idle) { lv_timer_delete(s_idle); s_idle = NULL; }
    if (s_title) {
        lv_obj_set_style_bg_opa(s_title, LV_OPA_TRANSP, 0);
        uint32_t n = lv_obj_get_child_count(s_title);
        for (uint32_t k = 0; k < n; k++) {
            lv_obj_t *c = lv_obj_get_child(s_title, k);
            if (lv_obj_check_type(c, &lv_label_class)) lv_obj_set_style_text_color(c, lv_color_hex(C_INK), 0);
        }
        s_title = NULL;
    }
    if (canceled && pick) pick(-1, pa);
}
void wm_menu_close(void) { menus_close(true); }
bool wm_menu_open(void) { return s_blocker != NULL; }

/* ---- tracking ------------------------------------------------------------------------------ */
static void open_title(lv_obj_t *t, intptr_t idx);
static lv_obj_t *title_at(lv_point_t p, intptr_t *idx);

static void track(lv_point_t p)
{
    int dx = p.x - s_p0.x, dy = p.y - s_p0.y;
    if (dx * dx + dy * dy > PT(5) * PT(5)) s_moved = true;
    scroll_hover(p);
    int d, i;
    if (hit(p, &d, &i)) {
        if (i >= 0) set_hl(d, i);
        else if (L[d].hl >= 0 && !(L[d].it[L[d].hl].sub && s_depth > d + 1)) set_hl(d, -1);
        idle_kick();
        return;
    }
    if (s_title && p.y < PT(MENU_PT)) {      /* slide along the menubar to switch menus */
        intptr_t idx;
        lv_obj_t *t = title_at(p, &idx);
        if (t && t != s_title) open_title(t, idx);
        return;
    }
    int top = s_depth - 1;
    if (top >= 0 && L[top].hl >= 0 && !L[top].it[L[top].hl].sub) set_hl(top, -1);
}

static void release(lv_point_t p, bool lost)
{
    scroll_stop();
    if (s_scrolled) { s_scrolled = false; return; }
    int d, i;
    uint32_t held = lv_tick_elaps(s_t0);
    if (!lost && hit(p, &d, &i) && i >= 0 && !L[d].it[i].sub) {
        if (s_from_menu || s_moved || held > 350) { activate(d, i); return; }
        return;                               /* quick tap on a title: the menu stays open */
    }
    if (!s_from_menu && s_moved && held > 350 && !hit(p, &d, &i)) menus_close(true);   /* slid off and let go */
}

void wm_menu_event(lv_event_t *e)
{
    if (!s_blocker) return;
    lv_event_code_t c = lv_event_get_code(e);
    lv_indev_t *in = lv_indev_active();
    if (!in) return;
    lv_point_t p;
    lv_indev_get_point(in, &p);
    if (c == LV_EVENT_PRESSING) track(p);
    else if (c == LV_EVENT_RELEASED) release(p, false);
    else if (c == LV_EVENT_PRESS_LOST) release(p, true);
}

static void blocker_event(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    lv_indev_t *in = lv_indev_active();
    if (!in) return;
    lv_point_t p;
    lv_indev_get_point(in, &p);
    if (c == LV_EVENT_PRESSED) {
        s_p0 = p;
        s_t0 = lv_tick_get();
        s_moved = false;
        int d, i;
        scroll_hover(p);
        if (hit(p, &d, &i)) { s_from_menu = true; if (i >= 0) set_hl(d, i); return; }
        intptr_t idx;
        lv_obj_t *t = p.y < PT(MENU_PT) && s_title ? title_at(p, &idx) : NULL;
        if (t && t == s_title) { menus_close(true); return; }
        if (t) { s_from_menu = false; open_title(t, idx); return; }
        menus_close(true);
    } else if (c == LV_EVENT_PRESSING) track(p);
    else if (c == LV_EVENT_RELEASED) release(p, false);
}

/* ---- pop-up and contextual menus ------------------------------------------------------------- */
void wm_popup_menu(lv_obj_t *anchor, const wm_item_t *items, int n, int sel, void (*pick)(int, void *), void *arg)
{
    menus_close(true);
    lv_area_t a;
    lv_obj_get_coords(anchor, &a);
    s_anchor = anchor;
    s_pick = pick;
    s_pick_arg = arg;
    lv_obj_t *m = level_open(0, items, n, a.x1, a.y1, a.x2 - a.x1 + 1);
    if (sel >= 0 && sel < L[0].n && L[0].row[sel]) {
        lv_area_t ma, ra;
        lv_obj_get_coords(m, &ma);
        lv_obj_get_coords(L[0].row[sel], &ra);
        int y = a.y1 + (a.y2 - a.y1 - (ra.y2 - ra.y1)) / 2 - (ra.y1 - ma.y1);
        int h = ma.y2 - ma.y1 + 1, sh = PT(ui_screen_h());
        y = LV_CLAMP(PT(MENU_PT), y, sh - h - PT(2));
        lv_obj_set_y(m, y);
        lv_obj_set_y(L[0].shadow, y + PT(3));
        lv_obj_update_layout(m);
        set_hl(0, sel);
    } else {
        /* no current item (control strip modules): open above the anchor in the lower half */
        lv_area_t ma;
        lv_obj_get_coords(m, &ma);
        int h = ma.y2 - ma.y1 + 1;
        int y = a.y1 > PT(ui_screen_h()) / 2 ? a.y1 - h + ui_line() : a.y2 - ui_line();
        y = LV_MAX(PT(MENU_PT), y);
        lv_obj_set_y(m, y);
        lv_obj_set_y(L[0].shadow, y + PT(3));
        lv_obj_update_layout(m);
    }
    lv_indev_get_point(lv_indev_active(), &s_p0);
    s_t0 = lv_tick_get();
    s_moved = false;
    s_from_menu = false;
    plat_sound("menu_open");
}

void wm_context_menu(const wm_item_t *items, int n, int x, int y)
{
    menus_close(true);
    level_open(0, items, n, x + PT(1), y + PT(1), 0);
    s_from_menu = true;
    plat_sound("menu_open");
}

/* ---- menubar ----------------------------------------------------------------------------------- */
static void act_close(void *a) { (void)a; wm_close(wm_active()); }
static void act_close_all(void *a) { (void)a; for (wm_win_t *w = s_wins; w; w = w->next) wm_close(w); }
static void act_zoom(void *a) { (void)a; if (wm_active()) wm_toggle_zoom(wm_active()); }
static void act_collapse(void *a) { (void)a; if (wm_active()) wm_toggle_collapse(wm_active()); }
static void act_popup(void *a) { (void)a; wm_win_t *w = wm_active(); if (w) wm__set_popup(w, !w->popup); }
static void act_lock(void *a) { (void)a; wm_set_touch_lock(true); }
/* File > Open...: any file, in the app for its kind */
static void doc_chosen(const char *path, void *arg)
{
    (void)arg;
    if (app_open_document(path)) return;
    static const char *const ok[] = { "OK" };
    wm_alert_kind(WM_STOP, "This file can't be opened.", "No Bench OS app opens that kind of file yet.", ok, 1, 0, NULL, NULL);
}
static void act_open_doc(void *a) { (void)a; ui_open_dialog("Open", "Desktop", "/sd", NULL, doc_chosen, NULL); }
static const wm_item_t DEF_FILE[] = { { "Open...", "Ctrl O", act_open_doc, NULL, false }, { NULL },
                                      { "Close Window", "Ctrl W", act_close, NULL, false }, { "Close All Windows", NULL, act_close_all, NULL, false } };
static const wm_item_t DEF_EDIT[] = { { "Undo", "Ctrl U", NULL, NULL, true }, { NULL }, { "Cut", "Ctrl X", NULL, NULL, true },
                                      { "Copy", "Ctrl C", NULL, NULL, true }, { "Paste", "Ctrl V", NULL, NULL, true } };
static const wm_item_t DEF_VIEW[] = { { "Lock Touch", "Ctrl L", act_lock, NULL, false } };
static void sp_empty(void *a) { (void)a; app_open("files", "trash:empty"); }
static void sp_sleep(void *a) { (void)a; desk_sleep(); }
static void sp_restart(void *a) { (void)a; desk_ask_restart(); }
static void sp_off(void *a) { (void)a; desk_ask_off(); }
static const wm_item_t DEF_SPECIAL[] = { { "Empty Trash...", NULL, sp_empty, NULL, false }, { NULL }, { "Sleep", NULL, sp_sleep, NULL, false },
                                         { "Restart...", NULL, sp_restart, NULL, false }, { "Shut Down...", NULL, sp_off, NULL, false } };
/* the desktop's own menus (and any window without menus of its own), the Special menu included */
static const wm_menu_t DEF_MENUS[] = { { "File", DEF_FILE, 4 }, { "Edit", DEF_EDIT, 5 }, { "View", DEF_VIEW, 1 }, { "Special", DEF_SPECIAL, 5 } };

/* an app's window with no menus of its own: just File and Edit (View and Special are the desktop's) */
static const wm_menu_t APP_MENUS[] = { { "File", DEF_FILE, 4 }, { "Edit", DEF_EDIT, 5 } };
static const wm_menu_t *menus_of(wm_win_t *w, int *n)
{
    if (w && w->cfg.menu_count) { *n = w->cfg.menu_count; return w->cfg.menus; }
    bool desktop = !w || !w->cfg.app_name || !strcmp(w->cfg.app_name, "Desktop") || !strcmp(w->cfg.app_name, "Control Panels");
    if (!desktop) { *n = 2; return APP_MENUS; }
    *n = 4;
    return DEF_MENUS;
}

static void act_window(void *a)
{
    wm_win_t *w = a;
    for (wm_win_t *o = s_wins; o; o = o->next)
        if (o == w) {
            if (w->hidden) wm__show_app(w->cfg.app_name, true);
            if (w->collapsed) wm_toggle_collapse(w);
            if (w->popup && !w->popped) wm__set_popup(w, false);
            wm_focus(w);
        }
}

static void act_balloons(void *a) { (void)a; s_balloons = !s_balloons; }
bool wm_balloons(void) { return s_balloons; }
static void act_shortcuts(void *a)
{
    (void)a;
    static const char *const ok[] = { "OK" };
    wm_alert_kind(WM_NOTE, "Keyboard shortcuts",
                  "Ctrl W close window \xc2\xb7 Ctrl M collapse \xc2\xb7 Ctrl Z zoom \xc2\xb7 Ctrl Tab next window \xc2\xb7 "
                  "Ctrl L lock or unlock touch \xc2\xb7 Esc closes menus and cancels alerts \xc2\xb7 Enter presses the default button.",
                  ok, 1, 0, NULL, NULL);
}

/* Application menu */
static const char *s_apps[10];
static int s_napps;
static const char *app_icon(const char *name)
{
    if (!name || !strcmp(name, "Desktop")) return "bench";
    for (int i = 0; i < app_count(); i++) { const app_t *a = app_at(i); if (a && !strcmp(a->name, name)) return a->icon; }
    const char *lua = lrt_icon_named(name);          /* a Lua app: its package icon */
    return lua ? lua : "app";
}
static const char *front_app(void) { wm_win_t *w = wm_active(); return w && w->cfg.app_name ? w->cfg.app_name : "Desktop"; }
static void act_hide_front(void *a) { (void)a; wm__show_app(front_app(), false); }
static void act_hide_others(void *a)
{
    (void)a;
    const char *f = front_app();
    for (int i = 0; i < s_napps; i++) if (strcmp(s_apps[i], f) && strcmp(s_apps[i], "Desktop")) wm__show_app(s_apps[i], false);
}
static void act_show_all(void *a) { (void)a; for (int i = 0; i < s_napps; i++) wm__show_app(s_apps[i], true); }
static void act_switch(void *a)
{
    const char *app = a;
    wm__show_app(app, true);
    wm_win_t *top = NULL;
    int n = lv_obj_get_child_count(s_winlayer);
    for (int i = n - 1; i >= 0 && !top; i--) {
        wm_win_t *w = wm__win_of(lv_obj_get_child(s_winlayer, i));
        if (w && w->cfg.app_name && !strcmp(w->cfg.app_name, app) && wm__visible(w)) top = w;
    }
    if (top) wm_focus(top);
}

static void collect_apps(void)
{
    s_napps = 0;
    s_apps[s_napps++] = "Desktop";
    for (wm_win_t *w = s_wins; w && s_napps < 10; w = w->next) {
        if (w->closing || !w->cfg.app_name) continue;
        bool dup = false;
        for (int i = 0; i < s_napps; i++) if (!strcmp(s_apps[i], w->cfg.app_name)) dup = true;
        if (!dup) s_apps[s_napps++] = w->cfg.app_name;
    }
}

static void open_title(lv_obj_t *t, intptr_t idx)
{
    level_close_from(0);
    ensure_blocker();
    if (s_title && s_title != t) {
        lv_obj_set_style_bg_opa(s_title, LV_OPA_TRANSP, 0);
        uint32_t n = lv_obj_get_child_count(s_title);
        for (uint32_t k = 0; k < n; k++) { lv_obj_t *c = lv_obj_get_child(s_title, k); if (lv_obj_check_type(c, &lv_label_class)) lv_obj_set_style_text_color(c, lv_color_hex(C_INK), 0); }
    }
    s_title = t;
    s_title_idx = idx;
    lv_obj_set_style_bg_color(t, lv_color_hex(C_SEL), 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    uint32_t nc = lv_obj_get_child_count(t);
    for (uint32_t k = 0; k < nc; k++) { lv_obj_t *c = lv_obj_get_child(t, k); if (lv_obj_check_type(c, &lv_label_class)) lv_obj_set_style_text_color(c, lv_color_hex(C_HI), 0); }
    lv_area_t a;
    lv_obj_get_coords(t, &a);
    int y = PT(MENU_PT) - ui_hair();
    static wm_item_t dyn[MAXIT];
    static char dyn_lab[MAXIT][64];
    int n = 0;
    wm_win_t *w = wm_active();
    if (idx == MENU_SYS) {
        level_open(0, s_sys, s_sys_n, a.x1, y, 0);
    } else if (idx == MENU_WINDOW) {
        int cnt = lv_obj_get_child_count(s_winlayer);
        for (int i = cnt - 1; i >= 0 && n < MAXIT - 6; i--) {
            wm_win_t *o = wm__win_of(lv_obj_get_child(s_winlayer, i));
            if (!o || o->closing) continue;
            snprintf(dyn_lab[n], sizeof dyn_lab[n], "%s%s", o->title_s, o->hidden ? " (hidden)" : "");
            dyn[n] = (wm_item_t){ .label = dyn_lab[n], .fn = act_window, .arg = o, .checked = o == w };
            n++;
        }
        if (!n) dyn[n++] = (wm_item_t){ .label = "No windows", .disabled = true };
        dyn[n++] = (wm_item_t){ 0 };
        dyn[n++] = (wm_item_t){ .label = "Zoom Window", .shortcut = "Ctrl Z", .fn = act_zoom, .disabled = !w };
        dyn[n++] = (wm_item_t){ .label = "Collapse Window", .shortcut = "Ctrl M", .fn = act_collapse, .disabled = !w };
        dyn[n++] = (wm_item_t){ .label = "As Pop-up Window", .fn = act_popup, .disabled = !w, .checked = w && w->popup };
        level_open(0, dyn, n, a.x1, y, 0);
    } else if (idx == MENU_HELP) {
        dyn[n++] = (wm_item_t){ .label = s_balloons ? "Hide Balloons" : "Show Balloons", .fn = act_balloons };
        dyn[n++] = (wm_item_t){ 0 };
        dyn[n++] = (wm_item_t){ .label = "Keyboard Shortcuts...", .fn = act_shortcuts };
        level_open(0, dyn, n, a.x1, y, 0);
    } else if (idx == MENU_APP) {
        collect_apps();
        const char *f = front_app();
        snprintf(dyn_lab[0], sizeof dyn_lab[0], "Hide %s", f);
        dyn[n++] = (wm_item_t){ .label = dyn_lab[0], .fn = act_hide_front, .disabled = !strcmp(f, "Desktop") };
        dyn[n++] = (wm_item_t){ .label = "Hide Others", .fn = act_hide_others, .disabled = s_napps < 2 };
        dyn[n++] = (wm_item_t){ .label = "Show All", .fn = act_show_all };
        dyn[n++] = (wm_item_t){ 0 };
        for (int i = 0; i < s_napps; i++)
            dyn[n++] = (wm_item_t){ .label = s_apps[i], .fn = act_switch, .arg = (void *)s_apps[i], .icon = app_icon(s_apps[i]), .checked = !strcmp(s_apps[i], f) };
        lv_obj_t *m = level_open(0, dyn, n, 0, y, 0);
        int mw = lv_obj_get_width(m), x = a.x2 - mw + 1;
        lv_obj_set_x(m, LV_MAX(0, x));
        lv_obj_set_x(L[0].shadow, LV_MAX(0, x) + PT(3));
    } else {
        int nm;
        const wm_menu_t *menus = menus_of(w, &nm);
        if (idx >= 0 && idx < nm) level_open(0, menus[idx].items, menus[idx].count, a.x1, y, 0);
    }
    plat_sound("menu_open");
}

static void on_title(lv_event_t *e)
{
    lv_obj_t *t = lv_event_get_current_target_obj(e);
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) {
        lv_indev_get_point(lv_indev_active(), &s_p0);
        s_t0 = lv_tick_get();
        s_moved = false;
        s_from_menu = false;
        open_title(t, (intptr_t)lv_event_get_user_data(e));
    } else wm_menu_event(e);
}

static lv_obj_t *title_at(lv_point_t p, intptr_t *idx)
{
    lv_obj_t *cands[2] = { s_menus_row, NULL };
    for (int k = 0; k < 2; k++) {
        lv_obj_t *row = cands[k];
        if (!row) continue;
        uint32_t n = lv_obj_get_child_count(row);
        for (uint32_t i = 0; i < n; i++) {
            lv_obj_t *t = lv_obj_get_child(row, i);
            lv_area_t a;
            lv_obj_get_coords(t, &a);
            if (p.x >= a.x1 && p.x <= a.x2) { *idx = (intptr_t)lv_obj_get_user_data(t); return t; }
        }
    }
    if (s_app_title) {
        lv_area_t a;
        lv_obj_get_coords(s_app_title, &a);
        if (p.x >= a.x1 && p.x <= a.x2) { *idx = MENU_APP; return s_app_title; }
    }
    return NULL;
}

static lv_obj_t *menu_title(const char *text, intptr_t idx, bool logo)
{
    lv_obj_t *t = lv_obj_create(s_menus_row);
    lv_obj_remove_style_all(t);
    lv_obj_set_size(t, LV_SIZE_CONTENT, PT(MENU_PT) - ui_line());
    lv_obj_set_style_pad_hor(t, PT(7), 0);
    lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(t, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_remove_flag(t, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_user_data(t, (void *)idx);
    if (logo) {
        lv_obj_set_width(t, PT(31));
        lv_obj_t *lg = wm_icon(t, "bench", 16);
        lv_obj_remove_flag(lg, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_center(lg);
    } else {
        lv_obj_t *l = ui_label(t, text, T5F_UI, C_INK);
        lv_obj_center(l);
    }
    lv_obj_add_event_cb(t, on_title, LV_EVENT_PRESSED, (void *)idx);
    lv_obj_add_event_cb(t, on_title, LV_EVENT_PRESSING, (void *)idx);
    lv_obj_add_event_cb(t, on_title, LV_EVENT_RELEASED, (void *)idx);
    lv_obj_add_event_cb(t, on_title, LV_EVENT_PRESS_LOST, (void *)idx);
    return t;
}

void wm__menubar_refresh(void)
{
    if (!s_menus_row) return;
    if (s_blocker && s_title) menus_close(true);
    lv_obj_clean(s_menus_row);
    menu_title(NULL, MENU_SYS, true);
    wm_win_t *w = wm_active();
    int nm;
    const wm_menu_t *menus = menus_of(w, &nm);
    for (int i = 0; i < nm; i++) menu_title(menus[i].title, i, false);
    menu_title("Window", MENU_WINDOW, false);
    menu_title("Help", MENU_HELP, false);
    if (s_app_label) {
        const char *f = front_app();
        lv_label_set_text(s_app_label, f);
        if (s_app_icon) lv_obj_delete(s_app_icon);
        s_app_icon = wm_icon(s_app_title, app_icon(f), 16);
        lv_obj_remove_flag(s_app_icon, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_move_to_index(s_app_icon, 0);
    }
}

/* the battery in the menu bar: an outline filled to the charge, with the percentage */
static lv_obj_t *s_batt, *s_batt_pct;
static void batt_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int v = (int)(intptr_t)lv_obj_get_user_data(o), pct = v & 0xff, t = LV_MAX(1, ui_hair());
    bool charging = v & 0x100;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_TRANSP;
    d.border_color = lv_color_hex(C_INK);
    d.border_width = t;
    lv_area_t body = { a.x1, a.y1 + PT(2), a.x2 - PT(3), a.y2 - PT(2) };
    lv_draw_rect(l, &d, &body);
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(C_INK);
    lv_area_t nub = { a.x2 - PT(2), a.y1 + PT(5), a.x2, a.y2 - PT(5) };
    lv_draw_rect(l, &d, &nub);
    int w = (body.x2 - body.x1 - 4 * t) * LV_CLAMP(0, pct, 100) / 100;
    d.bg_color = lv_color_hex(charging ? 0x0b7a5c : pct <= 15 ? 0xc42d16 : C_INK2);
    lv_area_t fill = { body.x1 + 2 * t, body.y1 + 2 * t, body.x1 + 2 * t + w, body.y2 - 2 * t };
    if (w > 0) lv_draw_rect(l, &d, &fill);
}
static void batt_paint(void)
{
    if (!s_batt) return;
    plat_battery_t b;
    plat_battery(&b);
    if (!b.ready || b.percent < 0) { lv_obj_add_flag(s_batt, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(s_batt_pct, LV_OBJ_FLAG_HIDDEN); return; }
    lv_obj_remove_flag(s_batt, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_batt_pct, LV_OBJ_FLAG_HIDDEN);
    intptr_t v = LV_CLAMP(0, b.percent, 100) | (b.charging ? 0x100 : 0);
    if ((intptr_t)lv_obj_get_user_data(s_batt) != v) { lv_obj_set_user_data(s_batt, (void *)v); lv_obj_invalidate(s_batt); }
    char t[12];
    snprintf(t, sizeof t, "%d%%", b.percent);
    lv_label_set_text(s_batt_pct, t);
}
static void batt_click(lv_event_t *e) { (void)e; app_open("panels", "energy"); }      /* opens the Energy panel */
static void clock_tick(lv_timer_t *t)
{
    (void)t;
    if (!s_clock) return;
    char b[24];
    plat_time_text(b, sizeof b);
    lv_label_set_text(s_clock, b);
    batt_paint();
}

void wm__lock_badge(bool on) { if (s_lockbadge) { if (on) lv_obj_remove_flag(s_lockbadge, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s_lockbadge, LV_OBJ_FLAG_HIDDEN); } }

void wm__menubar_build(void)
{
    s_blocker = NULL;
    s_title = NULL;
    s_depth = 0;
    s_app_icon = NULL;
    s_menubar = wm__plain(lv_layer_top(), 0, 0, PT(ui_screen_w()), PT(MENU_PT), C_BAR);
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
    lv_obj_t *bw = lv_obj_create(right);
    lv_obj_remove_style_all(bw);
    lv_obj_set_size(bw, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_layout(bw, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(bw, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bw, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(bw, PT(3), 0);
    lv_obj_remove_flag(bw, LV_OBJ_FLAG_SCROLLABLE);
    s_batt = lv_obj_create(bw);
    lv_obj_remove_style_all(s_batt);
    lv_obj_set_size(s_batt, PT(22), PT(13));
    lv_obj_remove_flag(s_batt, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_batt, batt_draw, LV_EVENT_DRAW_MAIN, NULL);
    s_batt_pct = ui_label(bw, "", T5F_META, C_INK);
    lv_obj_add_flag(bw, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(bw, batt_click, LV_EVENT_CLICKED, NULL);
    batt_paint();
    s_clock = ui_label(right, "--:--", T5F_UI, C_INK);
    /* the Application menu: icon and name of the app in front */
    s_app_title = lv_obj_create(right);
    lv_obj_remove_style_all(s_app_title);
    lv_obj_set_size(s_app_title, LV_SIZE_CONTENT, LV_PCT(100));
    lv_obj_set_style_border_side(s_app_title, LV_BORDER_SIDE_LEFT, 0);
    lv_obj_set_style_border_color(s_app_title, lv_color_hex(C_SH), 0);
    lv_obj_set_style_border_width(s_app_title, ui_hair(), 0);
    lv_obj_set_style_pad_hor(s_app_title, PT(8), 0);
    lv_obj_set_layout(s_app_title, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(s_app_title, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_app_title, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_app_title, PT(5), 0);
    lv_obj_add_flag(s_app_title, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_app_title, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_remove_flag(s_app_title, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_user_data(s_app_title, (void *)(intptr_t)MENU_APP);
    s_app_label = ui_label(s_app_title, "Desktop", T5F_UI, C_INK);
    for (int k = 0; k < 4; k++) {
        static const lv_event_code_t codes[] = { LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST };
        lv_obj_add_event_cb(s_app_title, on_title, codes[k], (void *)(intptr_t)MENU_APP);
    }
    static lv_timer_t *t;
    if (!t) t = lv_timer_create(clock_tick, 1000, NULL);
    clock_tick(NULL);
    wm__menubar_refresh();
}

void wm__menus_reset(void) { scroll_stop(); s_blocker = NULL; s_title = NULL; s_depth = 0; s_pick = NULL; if (s_idle) { lv_timer_delete(s_idle); s_idle = NULL; } }

/* keyboard: arrows move, Enter picks, Esc closes */
bool wm__menus_key(uint32_t key)
{
    if (!s_blocker) return false;
    int d = s_depth - 1;
    if (d < 0) { menus_close(true); return true; }
    if (key == LV_KEY_ESC) { menus_close(true); return true; }
    if (key == LV_KEY_LEFT && d > 0) { level_close_from(d); return true; }
    if (key == LV_KEY_RIGHT && L[d].hl >= 0 && L[d].it[L[d].hl].sub && s_depth > d + 1) {
        for (int i = 0; i < L[d + 1].n; i++) if (item_live(&L[d + 1], i)) { set_hl(d + 1, i); break; }
        return true;
    }
    if (key == LV_KEY_ENTER && L[d].hl >= 0) { if (!L[d].it[L[d].hl].sub) activate(d, L[d].hl); return true; }
    if (key == LV_KEY_UP || key == LV_KEY_DOWN) {
        int step = key == LV_KEY_DOWN ? 1 : -1, i = L[d].hl;
        for (int k = 0; k < L[d].n; k++) {
            i = (i + step + L[d].n) % L[d].n;
            if (item_live(&L[d], i)) { set_hl(d, i); break; }
        }
        return true;
    }
    return true;
}

/* ---- balloon help --------------------------------------------------------------------------------- */
typedef struct { lv_obj_t *o; const char *title, *text; } help_t;
static help_t s_help[64];
static lv_obj_t *s_balloon;
static lv_timer_t *s_balloon_t;
static void help_gone(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_current_target_obj(e);
    for (int i = 0; i < 64; i++) if (s_help[i].o == o) s_help[i].o = NULL;
}
void wm_help(lv_obj_t *obj, const char *title, const char *text)
{
    for (int i = 0; i < 64; i++)
        if (!s_help[i].o) { s_help[i] = (help_t){ obj, title, text }; lv_obj_add_event_cb(obj, help_gone, LV_EVENT_DELETE, NULL); return; }
}
static void balloon_hide(lv_timer_t *t)
{
    (void)t;
    s_balloon_t = NULL;
    if (s_balloon) { lv_obj_delete(s_balloon); s_balloon = NULL; }
}
void wm__balloon_check(lv_obj_t *pressed)
{
    if (!s_balloons) return;
    for (lv_obj_t *o = pressed; o; o = lv_obj_get_parent(o))
        for (int i = 0; i < 64; i++)
            if (s_help[i].o == o) {
                if (s_balloon) lv_obj_delete(s_balloon);
                if (s_balloon_t) lv_timer_delete(s_balloon_t);
                s_balloon = wm__plain(lv_layer_top(), 0, 0, PT(200), 10, C_HI);
                lv_obj_set_height(s_balloon, LV_SIZE_CONTENT);
                lv_obj_set_style_border_color(s_balloon, lv_color_hex(C_INK), 0);
                lv_obj_set_style_border_width(s_balloon, ui_line(), 0);
                lv_obj_set_style_radius(s_balloon, PT(10), 0);
                lv_obj_set_style_pad_all(s_balloon, PT(8), 0);
                lv_obj_set_layout(s_balloon, LV_LAYOUT_FLEX);
                lv_obj_set_flex_flow(s_balloon, LV_FLEX_FLOW_COLUMN);
                lv_obj_set_style_pad_row(s_balloon, PT(3), 0);
                if (s_help[i].title) ui_label(s_balloon, s_help[i].title, T5F_UI, C_INK);
                lv_obj_t *t = ui_label(s_balloon, s_help[i].text, T5F_BODY, C_INK);
                lv_obj_set_width(t, LV_PCT(100));
                lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
                lv_obj_update_layout(s_balloon);
                lv_area_t a;
                lv_obj_get_coords(o, &a);
                int bw = lv_obj_get_width(s_balloon), bh = lv_obj_get_height(s_balloon);
                int x = LV_CLAMP(PT(4), a.x1 + PT(20), PT(ui_screen_w()) - bw - PT(4));
                int y = a.y1 - bh - PT(6);
                if (y < PT(MENU_PT + 2)) y = a.y2 + PT(6);
                lv_obj_set_pos(s_balloon, x, y);
                s_balloon_t = lv_timer_create(balloon_hide, 5000, NULL);
                lv_timer_set_repeat_count(s_balloon_t, 1);
                return;
            }
}
