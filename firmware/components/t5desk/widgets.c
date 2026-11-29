// Platinum control kit (see widgets.h). Portable: LVGL + plat.h.
#include <stdio.h>
#include <string.h>
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

#define C_TRACK  0xaaaaaa
#define C_CTRL   0xdcdcdc     /* control face (checkbox, radio, arrows) */
#define C_PRESS  0x8c8c8c

/* ---- drawing helpers ------------------------------------------------------------------ */
static void fill(lv_layer_t *l, int x1, int y1, int x2, int y2, uint32_t c)
{
    if (x2 < x1 || y2 < y1) return;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(c);
    d.bg_opa = LV_OPA_COVER;
    lv_area_t a = { x1, y1, x2, y2 };
    lv_draw_rect(l, &d, &a);
}
static void frame(lv_layer_t *l, int x1, int y1, int x2, int y2, int w, uint32_t c, int radius)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_TRANSP;
    d.border_color = lv_color_hex(c);
    d.border_width = w;
    d.border_opa = LV_OPA_COVER;
    d.radius = radius;
    lv_area_t a = { x1, y1, x2, y2 };
    lv_draw_rect(l, &d, &a);
}
/* raised (or inset) 1-hairline bevel inside x1..x2 */
static void bevel(lv_layer_t *l, int x1, int y1, int x2, int y2, bool inset, int skip)
{
    int t = ui_hair();
    uint32_t a = inset ? C_SH : C_HI, b = inset ? C_HI : C_SH;
    fill(l, x1 + skip, y1, x2 - skip, y1 + t - 1, a);
    fill(l, x1, y1 + skip, x1 + t - 1, y2 - skip, a);
    fill(l, x1 + skip, y2 - t + 1, x2 - skip, y2, b);
    fill(l, x2 - t + 1, y1 + skip, x2, y2 - skip, b);
}
static void tri(lv_layer_t *l, lv_point_precise_t a, lv_point_precise_t b, lv_point_precise_t c, uint32_t col)
{
    lv_draw_triangle_dsc_t t;
    lv_draw_triangle_dsc_init(&t);
    t.color = lv_color_hex(col);
    t.p[0] = a; t.p[1] = b; t.p[2] = c;
    lv_draw_triangle(l, &t);
}
static void line(lv_layer_t *l, int x1, int y1, int x2, int y2, int w, lv_color_t c)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = c;
    d.width = w;
    d.p1 = (lv_point_precise_t){ x1, y1 };
    d.p2 = (lv_point_precise_t){ x2, y2 };
    lv_draw_line(l, &d);
}
static uint32_t hex_of(lv_color_t c) { return ((uint32_t)c.red << 16) | ((uint32_t)c.green << 8) | c.blue; }

static lv_obj_t *bare(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

/* ---- sounds ----------------------------------------------------------------------------- */
static void snd_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) plat_sound("press");
    else if (c == LV_EVENT_RELEASED) plat_sound("click");
}
void ui_sounds(lv_obj_t *o)
{
    lv_obj_add_event_cb(o, snd_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(o, snd_cb, LV_EVENT_RELEASED, NULL);
}

/* ---- glyphs ----------------------------------------------------------------------------- */
static void glyph_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *l = lv_event_get_layer(e);
    int kind = (int)(intptr_t)lv_event_get_user_data(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    lv_color_t c = lv_obj_get_style_text_color(o, 0);
    uint32_t hc = hex_of(c);
    int w = a.x2 - a.x1 + 1, h = a.y2 - a.y1 + 1, cx = a.x1 + w / 2, cy = a.y1 + h / 2;
    switch (kind) {
    case UI_GLYPH_CHECK: {
        int s = LV_MIN(w, h), x0 = cx - s / 2, y0 = cy - s / 2, t = LV_MAX(2, PT(2));
        line(l, x0 + s * 1 / 10, y0 + s * 5 / 10, x0 + s * 4 / 10, y0 + s * 8 / 10, t, c);
        line(l, x0 + s * 4 / 10, y0 + s * 8 / 10, x0 + s * 10 / 10, y0 + s * 1 / 10, t, c);
        break;
    }
    case UI_GLYPH_DASH: fill(l, a.x1 + w / 5, cy - PT(1), a.x2 - w / 5, cy + PT(1) - 1, hc); break;
    case UI_GLYPH_RIGHT: case UI_GLYPH_DISCLOSE_R: {
        int s = LV_MIN(w, h) * 3 / 4;
        tri(l, (lv_point_precise_t){ cx - s / 3, cy - s / 2 }, (lv_point_precise_t){ cx - s / 3, cy + s / 2 }, (lv_point_precise_t){ cx + s / 2, cy }, hc);
        break;
    }
    case UI_GLYPH_LEFT: {
        int s = LV_MIN(w, h) * 3 / 4;
        tri(l, (lv_point_precise_t){ cx + s / 3, cy - s / 2 }, (lv_point_precise_t){ cx + s / 3, cy + s / 2 }, (lv_point_precise_t){ cx - s / 2, cy }, hc);
        break;
    }
    case UI_GLYPH_DISCLOSE_D: case UI_GLYPH_DOWN: {
        int s = LV_MIN(w, h) * 3 / 4;
        tri(l, (lv_point_precise_t){ cx - s / 2, cy - s / 3 }, (lv_point_precise_t){ cx + s / 2, cy - s / 3 }, (lv_point_precise_t){ cx, cy + s / 2 }, hc);
        break;
    }
    case UI_GLYPH_UP: {
        int s = LV_MIN(w, h) * 3 / 4;
        tri(l, (lv_point_precise_t){ cx - s / 2, cy + s / 3 }, (lv_point_precise_t){ cx + s / 2, cy + s / 3 }, (lv_point_precise_t){ cx, cy - s / 2 }, hc);
        break;
    }
    case UI_GLYPH_UPDOWN: {
        int hw = w / 2, g = PT(1);
        tri(l, (lv_point_precise_t){ cx - hw, cy - g }, (lv_point_precise_t){ cx + hw, cy - g }, (lv_point_precise_t){ cx, cy - g - hw }, hc);
        tri(l, (lv_point_precise_t){ cx - hw, cy + g }, (lv_point_precise_t){ cx + hw, cy + g }, (lv_point_precise_t){ cx, cy + g + hw }, hc);
        break;
    }
    case UI_GLYPH_GRIP_V: {
        int t = ui_hair();
        for (int x = a.x1; x + t <= a.x2; x += 3 * t) { fill(l, x, a.y1, x + t - 1, a.y2, C_SH); fill(l, x + t, a.y1, x + 2 * t - 1, a.y2, C_HI); }
        break;
    }
    }
}
lv_obj_t *ui_glyph(lv_obj_t *parent, int kind, int w_pt, int h_pt)
{
    lv_obj_t *o = bare(parent);
    lv_obj_set_size(o, PT(w_pt), PT(h_pt));
    lv_obj_set_style_text_color(o, lv_color_hex(C_INK), 0);
    lv_obj_add_event_cb(o, glyph_draw, LV_EVENT_DRAW_MAIN, (void *)(intptr_t)kind);
    return o;
}

/* ---- checkbox ---------------------------------------------------------------------------- */
#define ST_MIXED LV_STATE_USER_1
static void check_box_draw(lv_event_t *e)
{
    lv_obj_t *box = lv_event_get_target_obj(e);
    lv_obj_t *row = lv_obj_get_parent(box);
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(box, &a);
    bool pressed = lv_obj_has_state(row, LV_STATE_PRESSED), dis = lv_obj_has_state(row, LV_STATE_DISABLED);
    int t = ui_hair();
    fill(l, a.x1, a.y1, a.x2, a.y2, pressed ? C_PRESS : C_CTRL);
    frame(l, a.x1, a.y1, a.x2, a.y2, t, dis ? C_DIM : C_INK, 0);
    bevel(l, a.x1 + t, a.y1 + t, a.x2 - t, a.y2 - t, pressed, 0);
    lv_color_t ink = lv_color_hex(dis ? C_DIM : C_INK);
    int s = a.x2 - a.x1;
    if (lv_obj_has_state(row, ST_MIXED)) fill(l, a.x1 + s / 4, a.y1 + s / 2 - t, a.x2 - s / 4, a.y1 + s / 2 + t - 1, dis ? C_DIM : C_INK);
    else if (lv_obj_has_state(row, LV_STATE_CHECKED)) {
        int w = LV_MAX(2, PT(2));
        line(l, a.x1 + s * 2 / 10, a.y1 + s * 5 / 10, a.x1 + s * 45 / 100, a.y1 + s * 8 / 10, w, ink);
        line(l, a.x1 + s * 45 / 100, a.y1 + s * 8 / 10, a.x1 + s * 11 / 10, a.y1 - s * 1 / 10, w, ink);   /* overhangs, as on OS 9 */
    }
}
static void check_toggle(lv_event_t *e)
{
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    lv_obj_remove_state(row, ST_MIXED);
    lv_obj_invalidate(row);
}
static void check_draw_refresh(lv_event_t *e) { lv_obj_invalidate(lv_obj_get_child(lv_event_get_current_target_obj(e), 0)); }

static lv_obj_t *check_row(lv_obj_t *parent, const char *text)
{
    lv_obj_t *r = bare(parent);
    lv_obj_set_size(r, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(r, PT(22), 0);
    lv_obj_set_layout(r, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, PT(5), 0);
    lv_obj_set_style_pad_right(r, PT(4), 0);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(r, PT(2));
    lv_obj_t *box = bare(r);
    lv_obj_set_size(box, PT(12), PT(12));
    lv_obj_t *lab = ui_label(r, text, T5F_UI, C_INK);
    lv_obj_set_style_text_color(lab, lv_color_hex(C_DIM), LV_STATE_DISABLED);
    ui_sounds(r);
    lv_obj_add_event_cb(r, check_draw_refresh, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(r, check_draw_refresh, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(r, check_draw_refresh, LV_EVENT_PRESS_LOST, NULL);
    return r;
}

lv_obj_t *ui_check(lv_obj_t *parent, const char *text, bool on, lv_event_cb_t cb, void *arg)
{
    lv_obj_t *r = check_row(parent, text);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CHECKABLE);
    if (on) lv_obj_add_state(r, LV_STATE_CHECKED);
    lv_obj_add_event_cb(lv_obj_get_child(r, 0), check_box_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(r, check_toggle, LV_EVENT_VALUE_CHANGED, NULL);
    if (cb) lv_obj_add_event_cb(r, cb, LV_EVENT_VALUE_CHANGED, arg);
    return r;
}
bool ui_check_get(lv_obj_t *c) { return lv_obj_has_state(c, LV_STATE_CHECKED); }
void ui_check_set(lv_obj_t *c, bool on)
{
    if (on) lv_obj_add_state(c, LV_STATE_CHECKED); else lv_obj_remove_state(c, LV_STATE_CHECKED);
    lv_obj_remove_state(c, ST_MIXED);
    lv_obj_invalidate(c);
}
void ui_check_set_mixed(lv_obj_t *c, bool m) { if (m) lv_obj_add_state(c, ST_MIXED); else lv_obj_remove_state(c, ST_MIXED); lv_obj_invalidate(c); }

/* ---- radio buttons ------------------------------------------------------------------------ */
static void radio_dot_draw(lv_event_t *e)
{
    lv_obj_t *dot = lv_event_get_target_obj(e);
    lv_obj_t *row = lv_obj_get_parent(dot);
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(dot, &a);
    bool on = lv_obj_has_state(row, LV_STATE_CHECKED), pressed = lv_obj_has_state(row, LV_STATE_PRESSED);
    int t = ui_hair();
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE;
    d.bg_opa = LV_OPA_COVER;
    d.bg_color = lv_color_hex(on || pressed ? C_PRESS : C_CTRL);
    d.border_color = lv_color_hex(C_INK);
    d.border_width = t;
    d.border_opa = LV_OPA_COVER;
    lv_draw_rect(l, &d, &a);
    /* highlight crescent: a lighter inner circle offset up-left */
    lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE;
    d.bg_opa = LV_OPA_COVER;
    int s = a.x2 - a.x1;
    lv_area_t hl = { a.x1 + 2 * t, a.y1 + 2 * t, a.x1 + s / 2 + t, a.y1 + s / 2 + t };
    d.bg_color = lv_color_hex(on || pressed ? 0xa8a8a8 : C_HI);
    lv_draw_rect(l, &d, &hl);
    if (on) {
        int r = s * 3 / 10;
        lv_area_t c = { a.x1 + s / 2 - r, a.y1 + s / 2 - r, a.x1 + s / 2 + r, a.y1 + s / 2 + r };
        d.bg_color = lv_color_hex(C_INK);
        d.border_color = lv_color_hex(C_HI);
        d.border_width = t;
        d.border_opa = LV_OPA_COVER;
        lv_draw_rect(l, &d, &c);
    }
}
static void radio_click(lv_event_t *e)
{
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    lv_obj_t *g = lv_obj_get_parent(row);
    uint32_t n = lv_obj_get_child_count(g);
    int sel = -1;
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *c = lv_obj_get_child(g, i);
        if (c == row) { sel = (int)i; lv_obj_add_state(c, LV_STATE_CHECKED); } else lv_obj_remove_state(c, LV_STATE_CHECKED);
        lv_obj_invalidate(c);
    }
    if ((int)(intptr_t)lv_obj_get_user_data(g) != sel) {
        lv_obj_set_user_data(g, (void *)(intptr_t)sel);
        lv_obj_send_event(g, LV_EVENT_VALUE_CHANGED, NULL);
    }
}
lv_obj_t *ui_radios(lv_obj_t *parent, const char *const *labels, int n, int sel, bool horizontal, lv_event_cb_t cb, void *arg)
{
    lv_obj_t *g = bare(parent);
    lv_obj_set_size(g, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_layout(g, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(g, horizontal ? LV_FLEX_FLOW_ROW_WRAP : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_column(g, PT(12), 0);
    lv_obj_set_user_data(g, (void *)(intptr_t)sel);
    for (int i = 0; i < n; i++) {
        lv_obj_t *r = check_row(g, labels[i]);
        lv_obj_add_event_cb(lv_obj_get_child(r, 0), radio_dot_draw, LV_EVENT_DRAW_MAIN, NULL);
        lv_obj_add_event_cb(r, radio_click, LV_EVENT_CLICKED, NULL);
        if (i == sel) lv_obj_add_state(r, LV_STATE_CHECKED);
    }
    if (cb) lv_obj_add_event_cb(g, cb, LV_EVENT_VALUE_CHANGED, arg);
    return g;
}
int ui_radios_get(lv_obj_t *g) { return (int)(intptr_t)lv_obj_get_user_data(g); }
void ui_radios_set(lv_obj_t *g, int sel)
{
    lv_obj_set_user_data(g, (void *)(intptr_t)sel);
    uint32_t n = lv_obj_get_child_count(g);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *c = lv_obj_get_child(g, i);
        if ((int)i == sel) lv_obj_add_state(c, LV_STATE_CHECKED); else lv_obj_remove_state(c, LV_STATE_CHECKED);
        lv_obj_invalidate(c);
    }
}

/* ---- pop-up menu button ------------------------------------------------------------------- */
typedef struct {
    wm_item_t items[24];
    char labels[24][48];
    int n, sel;
    lv_obj_t *lab, *swatch, *icon;
} popup_t;

static void popup_face_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int bw = ui_line(), r = PT(4);
    bool open = lv_obj_has_state(o, LV_STATE_CHECKED) || lv_obj_has_state(o, LV_STATE_PRESSED);
    bevel(l, a.x1 + bw, a.y1 + bw, a.x2 - bw, a.y2 - bw, open, r);
}
static void popup_set_face(lv_obj_t *p)
{
    popup_t *s = lv_obj_get_user_data(p);
    if (s->sel < 0 || s->sel >= s->n) return;
    lv_label_set_text(s->lab, s->labels[s->sel]);
    if (s->swatch) {
        uint32_t c = s->items[s->sel].swatch;
        lv_obj_set_style_bg_color(s->swatch, lv_color_hex(c & 0xffffff), 0);
    }
    if (s->icon) {
        lv_obj_delete(s->icon);
        s->icon = NULL;
    }
    if (s->items[s->sel].icon) {
        s->icon = wm_icon(p, s->items[s->sel].icon, 16);
        lv_obj_remove_flag(s->icon, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_move_to_index(s->icon, 0);
    }
}
static void popup_picked(int idx, void *arg)
{
    lv_obj_t *p = arg;
    popup_t *s = lv_obj_get_user_data(p);
    lv_obj_remove_state(p, LV_STATE_CHECKED);
    if (idx < 0 || idx == s->sel) { lv_obj_invalidate(p); return; }
    s->sel = idx;
    popup_set_face(p);
    lv_obj_send_event(p, LV_EVENT_VALUE_CHANGED, NULL);
}
static void popup_event(lv_event_t *e)
{
    lv_obj_t *p = lv_event_get_current_target_obj(e);
    popup_t *s = lv_obj_get_user_data(p);
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) {
        lv_obj_add_state(p, LV_STATE_CHECKED);
        for (int i = 0; i < s->n; i++) s->items[i].checked = i == s->sel;
        wm_popup_menu(p, s->items, s->n, s->sel, popup_picked, p);
    } else if (c == LV_EVENT_PRESSING || c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        wm_menu_event(e);
    } else if (c == LV_EVENT_DELETE) lv_free(s);
}
lv_obj_t *ui_popup(lv_obj_t *parent, const wm_item_t *items, int n, int sel, int min_w_pt, lv_event_cb_t cb, void *arg)
{
    popup_t *s = lv_malloc_zeroed(sizeof *s);
    s->n = LV_MIN(n, 24);
    s->sel = sel;
    bool swatches = false;
    for (int i = 0; i < s->n; i++) {
        s->items[i] = items[i];
        snprintf(s->labels[i], sizeof s->labels[i], "%s", items[i].label ? items[i].label : "");
        s->items[i].label = items[i].label ? s->labels[i] : NULL;
        if (items[i].swatch) swatches = true;
    }
    lv_obj_t *p = bare(parent);
    lv_obj_set_user_data(p, s);
    lv_obj_set_size(p, LV_SIZE_CONTENT, PT(20));
    lv_obj_set_style_min_width(p, PT(min_w_pt), 0);
    lv_obj_set_style_bg_color(p, lv_color_hex(C_FACE), 0);
    lv_obj_set_style_bg_color(p, lv_color_hex(C_PRESS), LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(p, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(p, ui_line(), 0);
    lv_obj_set_style_radius(p, PT(4), 0);
    lv_obj_set_style_pad_left(p, PT(6), 0);
    lv_obj_set_style_pad_right(p, PT(20), 0);
    lv_obj_set_layout(p, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(p, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(p, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(p, PT(5), 0);
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(p, PT(2));
    if (swatches) {
        s->swatch = bare(p);
        lv_obj_set_size(s->swatch, PT(18), PT(10));
        lv_obj_set_style_bg_opa(s->swatch, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(s->swatch, lv_color_hex(C_INK), 0);
        lv_obj_set_style_border_width(s->swatch, ui_hair(), 0);
    }
    s->lab = ui_label(p, "", T5F_UI, C_INK);
    lv_obj_set_style_text_color(s->lab, lv_color_hex(C_HI), LV_STATE_CHECKED);
    lv_obj_t *g = ui_glyph(p, UI_GLYPH_UPDOWN, 8, 14);
    lv_obj_add_flag(g, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_align(g, LV_ALIGN_RIGHT_MID, PT(14), 0);
    lv_obj_add_event_cb(p, popup_face_draw, LV_EVENT_DRAW_MAIN_END, NULL);
    lv_obj_add_event_cb(p, popup_event, LV_EVENT_ALL, NULL);
    popup_set_face(p);
    if (cb) lv_obj_add_event_cb(p, cb, LV_EVENT_VALUE_CHANGED, arg);
    return p;
}
int ui_popup_get(lv_obj_t *p) { return ((popup_t *)lv_obj_get_user_data(p))->sel; }
void ui_popup_set(lv_obj_t *p, int sel) { popup_t *s = lv_obj_get_user_data(p); s->sel = sel; popup_set_face(p); }

/* ---- slider -------------------------------------------------------------------------------- */
typedef struct { int min, max, value, ticks; bool pointed; } slider_t;
static int slider_x(lv_obj_t *o, slider_t *s, const lv_area_t *a)
{
    int tw = PT(s->pointed ? 11 : 9), span = (a->x2 - a->x1 + 1) - tw;
    int range = s->max - s->min;
    return a->x1 + tw / 2 + (range ? (s->value - s->min) * span / range : 0);
    (void)o;
}
static void slider_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    slider_t *s = lv_obj_get_user_data(o);
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int t = ui_hair(), tw = PT(s->pointed ? 11 : 9);
    /* groove */
    int gx1 = a.x1 + tw / 2 - PT(2), gx2 = a.x2 - tw / 2 + PT(2), gy1 = a.y1 + PT(5), gy2 = gy1 + PT(5);
    fill(l, gx1, gy1, gx2, gy2, C_BOX);
    frame(l, gx1, gy1, gx2, gy2, t, C_INK2, 0);
    fill(l, gx1 + t, gy1 + t, gx2 - t, gy1 + 2 * t - 1, C_SH);
    /* ticks */
    if (s->ticks > 1) {
        int span = (a.x2 - a.x1 + 1) - tw;
        for (int i = 0; i < s->ticks; i++) {
            int x = a.x1 + tw / 2 + span * i / (s->ticks - 1);
            fill(l, x, a.y1 + PT(18), x + t - 1, a.y1 + PT(21), C_INK2);
        }
    }
    /* indicator */
    int cx = slider_x(o, s, &a), x1 = cx - tw / 2, x2 = x1 + tw - 1, y1 = a.y1, y2 = a.y1 + PT(15) - 1;
    if (s->pointed) {
        int yb = y1 + PT(9);
        tri(l, (lv_point_precise_t){ x1, y1 }, (lv_point_precise_t){ x2, y1 }, (lv_point_precise_t){ x2, yb }, C_THUMB);
        tri(l, (lv_point_precise_t){ x1, y1 }, (lv_point_precise_t){ x2, yb }, (lv_point_precise_t){ x1, yb }, C_THUMB);
        tri(l, (lv_point_precise_t){ x1, yb }, (lv_point_precise_t){ x2, yb }, (lv_point_precise_t){ cx, y2 }, C_THUMB);
        lv_color_t ink = lv_color_hex(C_INK);
        line(l, x1, y1, x2, y1, t, ink);
        line(l, x1, y1, x1, yb, t, ink);
        line(l, x2, y1, x2, yb, t, ink);
        line(l, x1, yb, cx, y2, t, ink);
        line(l, x2, yb, cx, y2, t, ink);
        fill(l, x1 + t, y1 + t, x2 - t, y1 + 2 * t - 1, 0xd6d6ff);
        fill(l, x1 + t, y1 + t, x1 + 2 * t - 1, yb - t, 0xd6d6ff);
        fill(l, x2 - 2 * t + 1, y1 + 2 * t, x2 - t, yb - t, 0x5a5ac0);
    } else {
        fill(l, x1, y1, x2, y2, C_THUMB);
        frame(l, x1, y1, x2, y2, t, C_INK, 0);
        bevel(l, x1 + t, y1 + t, x2 - t, y2 - t, false, 0);
        for (int k = -1; k <= 1; k++) fill(l, x1 + 3 * t, (y1 + y2) / 2 + k * 2 * t, x2 - 3 * t, (y1 + y2) / 2 + k * 2 * t + t - 1, 0x4a4aa8);
    }
}
static void slider_event(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_current_target_obj(e);
    slider_t *s = lv_obj_get_user_data(o);
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_DELETE) { lv_free(s); return; }
    if (c == LV_EVENT_RELEASED) { plat_sound("click"); return; }
    if (c != LV_EVENT_PRESSED && c != LV_EVENT_PRESSING) return;
    if (c == LV_EVENT_PRESSED) plat_sound("press");
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int tw = PT(s->pointed ? 11 : 9), span = (a.x2 - a.x1 + 1) - tw;
    int v = s->min + (span > 0 ? (int)((int64_t)(p.x - a.x1 - tw / 2) * (s->max - s->min) / span) : 0);
    v = LV_CLAMP(s->min, v, s->max);
    if (s->ticks > 1) {               /* snap to a tick when close */
        int step = (s->max - s->min) / (s->ticks - 1), k = (v - s->min + step / 2) / LV_MAX(1, step);
        int snap = s->min + k * step;
        if (LV_ABS(snap - v) * 30 < (s->max - s->min)) v = snap;
    }
    if (v != s->value) { s->value = v; lv_obj_invalidate(o); lv_obj_send_event(o, LV_EVENT_VALUE_CHANGED, NULL); }
}
lv_obj_t *ui_slider(lv_obj_t *parent, int w_pt, int min, int max, int value, int ticks, bool pointed, lv_event_cb_t cb, void *arg)
{
    slider_t *s = lv_malloc_zeroed(sizeof *s);
    *s = (slider_t){ min, max, LV_CLAMP(min, value, max), ticks, pointed };
    lv_obj_t *o = bare(parent);
    lv_obj_set_user_data(o, s);
    lv_obj_set_size(o, PT(w_pt), PT(ticks > 1 ? 22 : 16));
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_set_ext_click_area(o, PT(10));          /* the thumb is small; the band around the track is not */
    lv_obj_add_event_cb(o, slider_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(o, slider_event, LV_EVENT_ALL, NULL);
    if (cb) lv_obj_add_event_cb(o, cb, LV_EVENT_VALUE_CHANGED, arg);
    return o;
}
int ui_slider_get(lv_obj_t *o) { return ((slider_t *)lv_obj_get_user_data(o))->value; }
void ui_slider_set(lv_obj_t *o, int v) { slider_t *s = lv_obj_get_user_data(o); s->value = LV_CLAMP(s->min, v, s->max); lv_obj_invalidate(o); }
void ui_slider_set_range(lv_obj_t *o, int min, int max) { slider_t *s = lv_obj_get_user_data(o); s->min = min; s->max = LV_MAX(min + 1, max); s->value = LV_CLAMP(s->min, s->value, s->max); lv_obj_invalidate(o); }

/* ---- group box ------------------------------------------------------------------------------ */
static void group_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *l = lv_event_get_layer(e);
    bool sec = (bool)(intptr_t)lv_event_get_user_data(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int t = ui_hair(), top = a.y1 + PT(8);
    if (sec) { frame(l, a.x1, top, a.x2, a.y2, t, C_BOX, 0); return; }
    frame(l, a.x1 + t, top + t, a.x2, a.y2, t, C_HI, 0);         /* etched: white line offset down-right */
    frame(l, a.x1, top, a.x2 - t, a.y2 - t, t, C_SH, 0);
}
lv_obj_t *ui_group(lv_obj_t *parent, const char *title, bool secondary)
{
    lv_obj_t *g = bare(parent);
    lv_obj_set_size(g, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_add_event_cb(g, group_draw, LV_EVENT_DRAW_MAIN, (void *)(intptr_t)secondary);
    lv_obj_t *body = bare(g);
    lv_obj_set_size(body, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_top(body, PT(16), 0);
    lv_obj_set_style_pad_hor(body, PT(10), 0);
    lv_obj_set_style_pad_bottom(body, PT(8), 0);
    lv_obj_set_layout(body, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(body, PT(2), 0);
    if (title && *title) {
        lv_obj_t *t = ui_label(g, title, secondary ? T5F_BODY : T5F_UI, C_INK);
        lv_obj_set_style_bg_color(t, lv_color_hex(C_FACE), 0);
        lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
        lv_obj_set_style_pad_hor(t, PT(3), 0);
        lv_obj_add_flag(t, LV_OBJ_FLAG_IGNORE_LAYOUT);
        lv_obj_update_layout(t);
        lv_obj_set_pos(t, PT(8), PT(8) - lv_obj_get_height(t) / 2);
    }
    return body;
}

/* ---- "Label:" rows and captions ----------------------------------------------------------- */
lv_obj_t *ui_labeled(lv_obj_t *parent, const char *label, int label_w_pt)
{
    lv_obj_t *r = bare(parent);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_layout(r, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, PT(5), 0);
    lv_obj_set_style_min_height(r, PT(24), 0);
    lv_obj_t *l = ui_label(r, label, T5F_UI, C_INK);
    lv_obj_set_width(l, PT(label_w_pt));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_t *slot = bare(r);
    lv_obj_set_size(slot, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_layout(slot, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(slot, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(slot, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(slot, PT(6), 0);
    return slot;
}
lv_obj_t *ui_caption(lv_obj_t *parent, const char *text, int indent_pt)
{
    lv_obj_t *l = ui_label(parent, text, T5F_BODY, C_INK2);
    lv_obj_set_style_pad_left(l, PT(indent_pt), 0);
    lv_obj_set_style_margin_top(l, -PT(3), 0);
    lv_obj_set_style_margin_bottom(l, PT(4), 0);
    return l;
}

/* ---- tabs ------------------------------------------------------------------------------------ */
typedef struct { lv_obj_t *tabs[8], *panes[8]; int n, sel; } tabs_t;
static void tab_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    bool on = lv_obj_has_state(o, LV_STATE_CHECKED);
    int s = PT(6), t = ui_hair(), y2 = a.y2 + (on ? t : 0);
    uint32_t f = on ? C_WELL : C_BOX;
    tri(l, (lv_point_precise_t){ a.x1, y2 }, (lv_point_precise_t){ a.x1 + s, a.y1 }, (lv_point_precise_t){ a.x2 - s, a.y1 }, f);
    tri(l, (lv_point_precise_t){ a.x1, y2 }, (lv_point_precise_t){ a.x2 - s, a.y1 }, (lv_point_precise_t){ a.x2, y2 }, f);
    lv_color_t ink = lv_color_hex(C_INK), hi = lv_color_hex(C_HI);
    line(l, a.x1, a.y2, a.x1 + s, a.y1, t, ink);
    line(l, a.x1 + s, a.y1, a.x2 - s, a.y1, t, ink);
    line(l, a.x2 - s, a.y1, a.x2, a.y2, t, ink);
    line(l, a.x1 + s + t, a.y1 + t, a.x2 - s - t, a.y1 + t, t, hi);
    line(l, a.x1 + 2 * t, a.y2, a.x1 + s + t, a.y1 + t, t, hi);
}
static void tab_click(lv_event_t *e)
{
    tabs_t *ts = lv_event_get_user_data(e);
    lv_obj_t *t = lv_event_get_current_target_obj(e);
    for (int i = 0; i < ts->n; i++) {
        bool on = ts->tabs[i] == t;
        if (on) ts->sel = i;
        if (on) lv_obj_add_state(ts->tabs[i], LV_STATE_CHECKED); else lv_obj_remove_state(ts->tabs[i], LV_STATE_CHECKED);
        if (on) { lv_obj_remove_flag(ts->panes[i], LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(ts->tabs[i]); }
        else lv_obj_add_flag(ts->panes[i], LV_OBJ_FLAG_HIDDEN);
    }
}
static void tabs_free(lv_event_t *e) { lv_free(lv_event_get_user_data(e)); }
lv_obj_t *ui_tabs(lv_obj_t *parent, const char *const *names, int n, int sel, lv_obj_t **panes_out)
{
    tabs_t *ts = lv_malloc_zeroed(sizeof *ts);
    ts->n = LV_MIN(n, 8);
    ts->sel = sel;
    lv_obj_t *c = bare(parent);
    lv_obj_set_size(c, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(c, 1);
    lv_obj_set_layout(c, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_event_cb(c, tabs_free, LV_EVENT_DELETE, ts);
    lv_obj_t *row = bare(c);
    lv_obj_set_size(row, LV_PCT(100), PT(22));
    lv_obj_set_layout(row, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_left(row, PT(6), 0);
    lv_obj_set_style_pad_column(row, -PT(5), 0);
    lv_obj_t *pane_box = bare(c);
    lv_obj_set_width(pane_box, LV_PCT(100));
    lv_obj_set_flex_grow(pane_box, 1);
    lv_obj_set_style_bg_color(pane_box, lv_color_hex(C_WELL), 0);
    lv_obj_set_style_bg_opa(pane_box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(pane_box, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(pane_box, ui_hair(), 0);
    lv_obj_set_style_margin_top(pane_box, -ui_hair(), 0);
    ui_bevel(pane_box, false);
    for (int i = 0; i < ts->n; i++) {
        lv_obj_t *t = bare(row);
        lv_obj_set_size(t, LV_SIZE_CONTENT, LV_PCT(100));
        lv_obj_set_style_pad_hor(t, PT(14), 0);
        lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(t, PT(2));
        lv_obj_add_event_cb(t, tab_draw, LV_EVENT_DRAW_MAIN, NULL);
        lv_obj_add_event_cb(t, tab_click, LV_EVENT_CLICKED, ts);
        ui_sounds(t);
        lv_obj_t *l = ui_label(t, names[i], T5F_UI, C_INK);
        lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -PT(2));
        ts->tabs[i] = t;
        lv_obj_t *p = bare(pane_box);
        lv_obj_set_size(p, LV_PCT(100), LV_PCT(100));
        lv_obj_set_style_pad_all(p, PT(10), 0);
        lv_obj_set_layout(p, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(p, PT(4), 0);
        ts->panes[i] = p;
        if (panes_out) panes_out[i] = p;
        if (i == sel) lv_obj_add_state(t, LV_STATE_CHECKED); else lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
    }
    /* Overlapping tabs, the chosen one drawn on top: fix each tab where the row's flex put it,
     * then take the row out of flex, so raising a tab changes only what's drawn over what. */
    lv_obj_update_layout(row);
    int32_t xs[8];
    for (int i = 0; i < ts->n; i++) xs[i] = lv_obj_get_x(ts->tabs[i]);
    lv_obj_set_layout(row, LV_LAYOUT_NONE);
    for (int i = 0; i < ts->n; i++) lv_obj_set_pos(ts->tabs[i], xs[i], 0);
    if (sel >= 0 && sel < ts->n) lv_obj_move_foreground(ts->tabs[sel]);
    return c;
}

/* ---- text field -------------------------------------------------------------------------------- */
lv_obj_t *ui_key_catcher(lv_obj_t *parent, lv_event_cb_t cb, void *arg)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, 1, 1);
    lv_obj_add_flag(o, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(o, cb, LV_EVENT_KEY, arg);
    ui_key_catcher_focus(o);
    return o;
}
void ui_key_catcher_focus(lv_obj_t *c)
{
    lv_group_t *g = lv_group_get_default();
    if (!g || !c || !lv_obj_is_valid(c)) return;
    if (lv_obj_get_group(c) != g) lv_group_add_obj(g, c);
    lv_group_focus_obj(c);
}
volatile bool ui_secret_typing;
static int s_secrets;
static void secret_deleted(lv_event_t *e)
{
    lv_obj_t *ta = lv_event_get_target_obj(e);
    lv_textarea_set_text(ta, "");                 /* don't leave it in freed memory */
    if (--s_secrets <= 0) { s_secrets = 0; ui_secret_typing = false; }
}
lv_obj_t *ui_secret_field(lv_obj_t *parent, int w_pt)
{
    lv_obj_t *ta = ui_field(parent, "", w_pt);
    lv_textarea_set_password_mode(ta, true);
    lv_textarea_set_password_show_time(ta, 0);    /* never show the last character typed */
    lv_textarea_set_password_bullet(ta, "*");      /* the fonts have no bullet glyph */
    s_secrets++;
    ui_secret_typing = true;
    lv_obj_add_event_cb(ta, secret_deleted, LV_EVENT_DELETE, NULL);
    return ta;
}
lv_obj_t *ui_field(lv_obj_t *parent, const char *text, int w_pt)
{
    lv_obj_t *ta = lv_textarea_create(parent);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_text(ta, text ? text : "");
    lv_obj_set_width(ta, PT(w_pt));
    lv_obj_set_height(ta, PT(22));
    lv_obj_set_style_text_font(ta, ui_font(T5F_BODY), 0);
    lv_obj_set_style_text_color(ta, lv_color_hex(C_INK), 0);
    lv_obj_set_style_bg_color(ta, lv_color_hex(C_HI), 0);
    lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(ta, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(ta, ui_hair(), 0);
    lv_obj_set_style_radius(ta, 0, 0);
    lv_obj_set_style_pad_hor(ta, PT(4), 0);
    lv_obj_set_style_pad_ver(ta, PT(3), 0);
    lv_obj_set_style_outline_color(ta, lv_color_hex(C_THUMB), LV_STATE_FOCUSED);
    lv_obj_set_style_outline_width(ta, PT(2), LV_STATE_FOCUSED);
    lv_obj_set_style_outline_pad(ta, 0, LV_STATE_FOCUSED);
    lv_obj_set_style_bg_color(ta, lv_color_hex(C_INK), LV_PART_CURSOR);
    lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_width(ta, LV_MAX(1, PT(1)), LV_PART_CURSOR);
    lv_obj_set_style_bg_color(ta, lv_color_hex(C_THUMB), LV_PART_SELECTED);
    lv_obj_set_scrollbar_mode(ta, LV_SCROLLBAR_MODE_OFF);
    return ta;
}

/* ---- little arrows ------------------------------------------------------------------------------ */
typedef struct { int dir; lv_timer_t *rep; } arrows_t;
static void arrows_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    arrows_t *s = lv_obj_get_user_data(o);
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int t = ui_hair(), my = (a.y1 + a.y2) / 2;
    bool pressed = lv_obj_has_state(o, LV_STATE_PRESSED);
    fill(l, a.x1, a.y1, a.x2, my, pressed && s->dir > 0 ? C_PRESS : C_CTRL);
    fill(l, a.x1, my, a.x2, a.y2, pressed && s->dir < 0 ? C_PRESS : C_CTRL);
    bevel(l, a.x1 + t, a.y1 + t, a.x2 - t, my - t, pressed && s->dir > 0, 0);
    bevel(l, a.x1 + t, my + t, a.x2 - t, a.y2 - t, pressed && s->dir < 0, 0);
    frame(l, a.x1, a.y1, a.x2, a.y2, t, C_INK, PT(3));
    fill(l, a.x1, my, a.x2, my + t - 1, C_INK);
    int cx = (a.x1 + a.x2) / 2, s3 = PT(3);
    int uy = (a.y1 + my) / 2, dy = (my + a.y2) / 2;
    tri(l, (lv_point_precise_t){ cx - s3, uy + s3 / 2 }, (lv_point_precise_t){ cx + s3, uy + s3 / 2 }, (lv_point_precise_t){ cx, uy - s3 / 2 - t }, C_INK);
    tri(l, (lv_point_precise_t){ cx - s3, dy - s3 / 2 }, (lv_point_precise_t){ cx + s3, dy - s3 / 2 }, (lv_point_precise_t){ cx, dy + s3 / 2 + t }, C_INK);
}
static void arrows_fire(lv_obj_t *o) { arrows_t *s = lv_obj_get_user_data(o); int d = s->dir; lv_obj_send_event(o, LV_EVENT_VALUE_CHANGED, &d); }
static void arrows_rep(lv_timer_t *t) { lv_obj_t *o = lv_timer_get_user_data(t); lv_timer_set_period(t, 90); arrows_fire(o); }
static void arrows_event(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_current_target_obj(e);
    arrows_t *s = lv_obj_get_user_data(o);
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) {
        lv_point_t p;
        lv_indev_get_point(lv_indev_active(), &p);
        lv_area_t a;
        lv_obj_get_coords(o, &a);
        s->dir = p.y < (a.y1 + a.y2) / 2 ? 1 : -1;
        plat_sound("press");
        arrows_fire(o);
        s->rep = lv_timer_create(arrows_rep, 400, o);
        lv_obj_invalidate(o);
    } else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        if (s->rep) { lv_timer_delete(s->rep); s->rep = NULL; }
        if (c == LV_EVENT_RELEASED) plat_sound("click");
        lv_obj_invalidate(o);
    } else if (c == LV_EVENT_DELETE) {
        if (s->rep) lv_timer_delete(s->rep);
        lv_free(s);
    }
}
lv_obj_t *ui_little_arrows(lv_obj_t *parent, lv_event_cb_t cb, void *arg)
{
    arrows_t *s = lv_malloc_zeroed(sizeof *s);
    lv_obj_t *o = bare(parent);
    lv_obj_set_user_data(o, s);
    lv_obj_set_size(o, PT(13), PT(23));
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(o, PT(8));
    lv_obj_add_event_cb(o, arrows_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(o, arrows_event, LV_EVENT_ALL, NULL);
    if (cb) lv_obj_add_event_cb(o, cb, LV_EVENT_VALUE_CHANGED, arg);
    return o;
}

/* ---- progress bar -------------------------------------------------------------------------------- */
static void progress_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int pct = (int)(intptr_t)lv_obj_get_user_data(o), t = ui_hair();
    fill(l, a.x1, a.y1, a.x2, a.y2, C_BOX);
    fill(l, a.x1 + t, a.y1 + t, a.x2 - t, a.y1 + 2 * t - 1, C_SH);
    int x = a.x1 + t + (a.x2 - a.x1 - 2 * t) * pct / 100;
    if (pct > 0) {
        fill(l, a.x1 + t, a.y1 + t, x, a.y2 - t, C_THUMB);
        fill(l, a.x1 + t, a.y1 + t, x, a.y1 + 2 * t - 1, 0xccccff);
        fill(l, a.x1 + t, a.y2 - 2 * t + 1, x, a.y2 - t, 0x6a6ad0);
        fill(l, x, a.y1 + t, x + t - 1, a.y2 - t, C_INK2);
    }
    frame(l, a.x1, a.y1, a.x2, a.y2, t, C_INK, 0);
}
lv_obj_t *ui_progress(lv_obj_t *parent, int w_pt)
{
    lv_obj_t *o = bare(parent);
    lv_obj_set_size(o, PT(w_pt), PT(12));
    lv_obj_add_event_cb(o, progress_draw, LV_EVENT_DRAW_MAIN, NULL);
    return o;
}
void ui_progress_set(lv_obj_t *o, int pct)
{
    pct = LV_CLAMP(0, pct, 100);
    if ((int)(intptr_t)lv_obj_get_user_data(o) == pct) return;
    lv_obj_set_user_data(o, (void *)(intptr_t)pct);
    lv_obj_invalidate(o);
}

/* ---- usage bar (About This Computer): a gradient fill for what's used, a paler one for what's
 * set aside but not in use, in an inset well ------------------------------------------------ */
static void grad(lv_layer_t *l, int x1, int y1, int x2, int y2, uint32_t top, uint32_t bot)
{
    if (x2 < x1 || y2 < y1) return;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_COVER;
    d.bg_grad.dir = LV_GRAD_DIR_VER;
    d.bg_grad.stops_count = 2;
    d.bg_grad.stops[0].color = lv_color_hex(top); d.bg_grad.stops[0].opa = LV_OPA_COVER; d.bg_grad.stops[0].frac = 0;
    d.bg_grad.stops[1].color = lv_color_hex(bot); d.bg_grad.stops[1].opa = LV_OPA_COVER; d.bg_grad.stops[1].frac = 255;
    lv_area_t a = { x1, y1, x2, y2 };
    lv_draw_rect(l, &d, &a);
}
static void usage_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    uint32_t v = (uint32_t)(uintptr_t)lv_obj_get_user_data(o);
    int used = v & 0xffff, resv = v >> 16, t = ui_hair();
    fill(l, a.x1, a.y1, a.x2, a.y2, 0xf4f4f4);
    int ix1 = a.x1 + t, ix2 = a.x2 - t, iy1 = a.y1 + t, iy2 = a.y2 - t, w = ix2 - ix1 + 1;
    int xr = ix1 + w * LV_MAX(used, resv) / 1000 - 1, xu = ix1 + w * used / 1000 - 1;
    grad(l, ix1, iy1, xr, iy2, 0xe8e8ff, 0xb4b4e8);                      /* set aside */
    grad(l, ix1, iy1, xu, iy2, 0x9c9cff, 0x3434b4);                      /* in use */
    if (used > 0) fill(l, ix1, iy1, xu, iy1 + t - 1, 0xd0d0ff);           /* a highlight along the top */
    fill(l, ix1, iy1, ix2, iy1 + t - 1, C_SH);                           /* the well's inner shadow */
    fill(l, ix1, iy1, ix1 + t - 1, iy2, C_SH);
    frame(l, a.x1, a.y1, a.x2, a.y2, t, C_INK2, 0);
}
lv_obj_t *ui_usage(lv_obj_t *parent, int w_pt)
{
    lv_obj_t *o = bare(parent);
    lv_obj_set_size(o, PT(w_pt), PT(11));
    lv_obj_add_event_cb(o, usage_draw, LV_EVENT_DRAW_MAIN, NULL);
    return o;
}
void ui_usage_set(lv_obj_t *o, int used_permille, int reserved_permille)
{
    used_permille = LV_CLAMP(0, used_permille, 1000);
    reserved_permille = LV_CLAMP(0, reserved_permille, 1000);
    uintptr_t v = (uintptr_t)used_permille | ((uintptr_t)reserved_permille << 16);
    if ((uintptr_t)lv_obj_get_user_data(o) == v) return;
    lv_obj_set_user_data(o, (void *)v);
    lv_obj_invalidate(o);
}

/* ---- scroll view -------------------------------------------------------------------------------- */
#define SB_PT 16
#define AR_PT 15
typedef struct { lv_obj_t *content, *bar; int part; int grab_y, grab_scroll; lv_timer_t *rep; } sv_t;
enum { P_NONE, P_UP, P_DOWN, P_PAGE_UP, P_PAGE_DOWN, P_THUMB };

static void sv_metrics(sv_t *s, const lv_area_t *a, int *ty1, int *ty2, int *th1, int *th2, bool *can)
{
    int ar = PT(AR_PT);
    *ty1 = a->y1 + ar;
    *ty2 = a->y2 - ar;
    int track = *ty2 - *ty1 + 1;
    int view = lv_obj_get_height(s->content);
    int top = lv_obj_get_scroll_top(s->content), bottom = lv_obj_get_scroll_bottom(s->content);
    int total = view + top + bottom;
    *can = total > view + 1 && track > PT(16);
    if (!*can) { *th1 = *th2 = 0; return; }
    int h = LV_MAX(PT(16), (int)((int64_t)track * view / total));
    int pos = (int)((int64_t)(track - h) * top / LV_MAX(1, top + bottom));
    *th1 = *ty1 + pos;
    *th2 = *th1 + h - 1;
}
static void sv_bar_draw(lv_event_t *e)
{
    lv_obj_t *bar = lv_event_get_target_obj(e);
    sv_t *s = lv_obj_get_user_data(bar);
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(bar, &a);
    int t = ui_hair(), ty1, ty2, th1, th2;
    bool can;
    sv_metrics(s, &a, &ty1, &ty2, &th1, &th2, &can);
    fill(l, a.x1, a.y1, a.x2, a.y2, can ? C_TRACK : 0xdedede);
    fill(l, a.x1, ty1, a.x1 + t - 1, ty2, C_SH);
    fill(l, a.x1, a.y1, a.x1 + t - 1, a.y2, C_INK);            /* left edge line */
    for (int k = 0; k < 2; k++) {                               /* arrow boxes at each end */
        int y1 = k ? ty2 + 1 : a.y1, y2 = k ? a.y2 : ty1 - 1;
        bool pr = (k == 0 && s->part == P_UP) || (k == 1 && s->part == P_DOWN);
        fill(l, a.x1 + t, y1, a.x2, y2, pr ? C_PRESS : C_FACE);
        bevel(l, a.x1 + t, y1 + (k ? t : 0), a.x2, y2 - (k ? 0 : t), pr, 0);
        fill(l, a.x1, k ? y1 : y2 - t + 1, a.x2, k ? y1 + t - 1 : y2, C_INK);
        int cx = (a.x1 + t + a.x2) / 2, cy = (y1 + y2) / 2, s3 = PT(4);
        uint32_t ac = can ? C_INK : C_DIM;
        if (!k) tri(l, (lv_point_precise_t){ cx - s3, cy + s3 / 2 }, (lv_point_precise_t){ cx + s3, cy + s3 / 2 }, (lv_point_precise_t){ cx, cy - s3 / 2 - t }, ac);
        else tri(l, (lv_point_precise_t){ cx - s3, cy - s3 / 2 }, (lv_point_precise_t){ cx + s3, cy - s3 / 2 }, (lv_point_precise_t){ cx, cy + s3 / 2 + t }, ac);
    }
    if (!can) return;
    fill(l, a.x1 + t, th1, a.x2, th2, C_THUMB);
    fill(l, a.x1 + t, th1, a.x2, th1 + t - 1, C_INK);
    fill(l, a.x1 + t, th2 - t + 1, a.x2, th2, C_INK);
    fill(l, a.x1 + t, th1 + t, a.x2 - t, th1 + 2 * t - 1, 0xccccff);
    fill(l, a.x1 + t, th1 + t, a.x1 + 2 * t - 1, th2 - t, 0xccccff);
    fill(l, a.x2 - t + 1, th1 + t, a.x2, th2 - t, 0x6a6ad0);
    int cy = (th1 + th2) / 2;
    if (th2 - th1 > PT(12))
        for (int k = -2; k <= 2; k++) {
            int y = cy + k * 2 * t;
            fill(l, a.x1 + PT(4), y, a.x2 - PT(4), y + t - 1, 0x4a4aa8);
        }
}
static void sv_scroll(sv_t *s, int dy) { lv_obj_scroll_by_bounded(s->content, 0, -dy, LV_ANIM_OFF); }
static void sv_step(sv_t *s)
{
    int view = lv_obj_get_height(s->content);
    if (s->part == P_UP) sv_scroll(s, -PT(18));
    else if (s->part == P_DOWN) sv_scroll(s, PT(18));
    else if (s->part == P_PAGE_UP) sv_scroll(s, -(view - PT(18)));
    else if (s->part == P_PAGE_DOWN) sv_scroll(s, view - PT(18));
}
static void sv_rep(lv_timer_t *t) { sv_t *s = lv_timer_get_user_data(t); lv_timer_set_period(t, 70); sv_step(s); }
static void sv_bar_event(lv_event_t *e)
{
    lv_obj_t *bar = lv_event_get_current_target_obj(e);
    sv_t *s = lv_obj_get_user_data(bar);
    lv_event_code_t c = lv_event_get_code(e);
    lv_point_t p;
    if (c == LV_EVENT_DELETE) { if (s->rep) lv_timer_delete(s->rep); lv_free(s); return; }
    if (c == LV_EVENT_PRESSED) {
        lv_indev_get_point(lv_indev_active(), &p);
        lv_area_t a;
        lv_obj_get_coords(bar, &a);
        int ty1, ty2, th1, th2;
        bool can;
        sv_metrics(s, &a, &ty1, &ty2, &th1, &th2, &can);
        if (!can) return;
        s->part = p.y < ty1 ? P_UP : p.y > ty2 ? P_DOWN : p.y < th1 ? P_PAGE_UP : p.y > th2 ? P_PAGE_DOWN : P_THUMB;
        plat_sound("press");
        if (s->part == P_THUMB) { s->grab_y = p.y; s->grab_scroll = lv_obj_get_scroll_top(s->content); }
        else { sv_step(s); s->rep = lv_timer_create(sv_rep, 350, s); }
        lv_obj_invalidate(bar);
    } else if (c == LV_EVENT_PRESSING && s->part == P_THUMB) {
        lv_indev_get_point(lv_indev_active(), &p);
        lv_area_t a;
        lv_obj_get_coords(bar, &a);
        int ty1, ty2, th1, th2;
        bool can;
        sv_metrics(s, &a, &ty1, &ty2, &th1, &th2, &can);
        int track = ty2 - ty1 + 1, h = th2 - th1 + 1, range = lv_obj_get_scroll_top(s->content) + lv_obj_get_scroll_bottom(s->content);
        int want = s->grab_scroll + (int)((int64_t)(p.y - s->grab_y) * range / LV_MAX(1, track - h));
        want = LV_CLAMP(0, want, range);
        lv_obj_scroll_to_y(s->content, want, LV_ANIM_OFF);
    } else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        if (s->rep) { lv_timer_delete(s->rep); s->rep = NULL; }
        if (s->part != P_NONE && c == LV_EVENT_RELEASED) plat_sound("click");
        s->part = P_NONE;
        lv_obj_invalidate(bar);
    }
}
static void sv_content_event(lv_event_t *e) { sv_t *s = lv_event_get_user_data(e); lv_obj_invalidate(s->bar); }

lv_obj_t *ui_scrollview(lv_obj_t *parent, bool horizontal_too)
{
    sv_t *s = lv_malloc_zeroed(sizeof *s);
    lv_obj_t *frame_o = bare(parent);
    lv_obj_set_size(frame_o, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_grow(frame_o, 1);
    lv_obj_set_layout(frame_o, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(frame_o, LV_FLEX_FLOW_ROW);
    s->content = bare(frame_o);
    lv_obj_set_height(s->content, LV_PCT(100));
    lv_obj_set_flex_grow(s->content, 1);
    lv_obj_add_flag(s->content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s->content, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scroll_dir(s->content, horizontal_too ? LV_DIR_ALL : LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s->content, LV_SCROLLBAR_MODE_OFF);
    s->bar = bare(frame_o);
    lv_obj_set_size(s->bar, PT(SB_PT), LV_PCT(100));
    lv_obj_add_flag(s->bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(s->bar, PT(6));            /* arrows and thumb easier to hit; the content still drags */
    lv_obj_add_flag(s->bar, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_set_user_data(s->bar, s);
    lv_obj_add_event_cb(s->bar, sv_bar_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(s->bar, sv_bar_event, LV_EVENT_ALL, NULL);
    lv_obj_add_event_cb(s->content, sv_content_event, LV_EVENT_SCROLL, s);
    lv_obj_add_event_cb(s->content, sv_content_event, LV_EVENT_SIZE_CHANGED, s);
    lv_obj_add_event_cb(s->content, sv_content_event, LV_EVENT_CHILD_CHANGED, s);
    lv_obj_add_event_cb(s->content, sv_content_event, LV_EVENT_LAYOUT_CHANGED, s);
    return s->content;
}
