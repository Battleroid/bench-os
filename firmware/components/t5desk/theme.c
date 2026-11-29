// Desktop theme helpers. Portable: LVGL only (device and PC simulator).
#include "t5desk/theme.h"

int ui_scale_q = 4;
int ui_scale_idx = UI_SCALE_2X;

void ui_set_scale(int idx)
{
    if (idx < 0 || idx > UI_SCALE_2X) idx = UI_SCALE_2X;
    ui_scale_idx = idx;
    ui_scale_q = idx == UI_SCALE_1X ? 2 : idx == UI_SCALE_15X ? 3 : 4;
}

int ui_screen_w(void) { return PX2PT(lv_display_get_horizontal_resolution(lv_display_get_default())); }
int ui_screen_h(void) { return PX2PT(lv_display_get_vertical_resolution(lv_display_get_default())); }
const lv_font_t *ui_font(int role) { return t5f_sets[ui_scale_idx][role]; }
lv_color_t ui_c(uint32_t hex) { return lv_color_hex(hex); }

lv_obj_t *ui_box(lv_obj_t *parent, int x, int y, int w, int h, uint32_t bg)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, PT(x), PT(y));
    if (w >= 0) lv_obj_set_width(o, PT(w));
    if (h >= 0) lv_obj_set_height(o, PT(h));
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

lv_obj_t *ui_label(lv_obj_t *parent, const char *text, int role, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, ui_font(role), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    if (role == T5F_LABEL) lv_obj_set_style_text_letter_space(l, ui_scale_q >= 3 ? 1 : 0, 0);
    return l;
}

void ui_frame(lv_obj_t *o, uint32_t color)
{
    lv_obj_set_style_border_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_border_width(o, ui_line(), 0);
    lv_obj_set_style_border_post(o, true, 0);
}

/* Bevel: drawn after the object's own background, inside its border, as four 1-hairline
 * rectangles. Follows the object's size, so resizing windows keeps it right. */
static void bevel_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    bool inset = (bool)(intptr_t)lv_event_get_user_data(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int bw = lv_obj_get_style_border_width(o, 0);
    a.x1 += bw; a.y1 += bw; a.x2 -= bw; a.y2 -= bw;
    int t = ui_hair();
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_COVER;
    lv_area_t r;
    d.bg_color = lv_color_hex(inset ? C_SH : C_HI);
    r = (lv_area_t){ a.x1, a.y1, a.x2, a.y1 + t - 1 }; lv_draw_rect(layer, &d, &r);
    r = (lv_area_t){ a.x1, a.y1, a.x1 + t - 1, a.y2 }; lv_draw_rect(layer, &d, &r);
    d.bg_color = lv_color_hex(inset ? C_HI : C_SH);
    r = (lv_area_t){ a.x1, a.y2 - t + 1, a.x2, a.y2 }; lv_draw_rect(layer, &d, &r);
    r = (lv_area_t){ a.x2 - t + 1, a.y1, a.x2, a.y2 }; lv_draw_rect(layer, &d, &r);
}

void ui_bevel(lv_obj_t *o, bool inset)
{
    lv_obj_add_event_cb(o, bevel_draw, LV_EVENT_DRAW_MAIN_END, (void *)(intptr_t)inset);
}

lv_obj_t *ui_well(lv_obj_t *parent)
{
    lv_obj_t *w = ui_box(parent, 0, 0, -1, -1, C_WELL);
    ui_bevel(w, true);
    lv_obj_set_style_pad_all(w, ui_hair(), 0);
    return w;
}

void ui_flex(lv_obj_t *o, lv_flex_flow_t flow, int gap_pt, int pad_pt)
{
    lv_obj_set_layout(o, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_set_style_pad_row(o, PT(gap_pt), 0);
    lv_obj_set_style_pad_column(o, PT(gap_pt), 0);
    lv_obj_set_style_pad_all(o, PT(pad_pt), 0);
}

static void button_draw(lv_event_t *e)
{
    lv_obj_t *b = lv_event_get_target_obj(e);
    bool pressed = lv_obj_has_state(b, LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(b, lv_color_hex(pressed ? 0x9a9a9a : 0xe4e4e4), 0);
}

lv_obj_t *ui_button(lv_obj_t *parent, const char *text, bool is_default, lv_event_cb_t cb, void *arg)
{
    lv_obj_t *b = lv_obj_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(b, lv_color_hex(0xe4e4e4), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x9a9a9a), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(b, ui_line(), 0);
    lv_obj_set_style_radius(b, PT(5), 0);
    lv_obj_set_style_pad_hor(b, PT(14), 0);
    lv_obj_set_style_pad_ver(b, PT(4), 0);
    if (is_default) {   /* the default button's heavy ring, as on OS 9 */
        lv_obj_set_style_outline_color(b, lv_color_hex(C_INK), 0);
        lv_obj_set_style_outline_width(b, ui_line(), 0);
        lv_obj_set_style_outline_pad(b, PT(2), 0);
    }
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(b, PT(4));
    lv_obj_t *l = ui_label(b, text, T5F_UI, C_INK);
    lv_obj_center(l);
    (void)button_draw;
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, arg);
    return b;
}

void ui_scrollbar_style(lv_obj_t *o)
{
    lv_obj_set_style_bg_color(o, lv_color_hex(C_THUMB), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_SCROLLBAR);
    lv_obj_set_style_border_color(o, lv_color_hex(C_INK), LV_PART_SCROLLBAR);
    lv_obj_set_style_border_width(o, ui_hair(), LV_PART_SCROLLBAR);
    lv_obj_set_style_width(o, PT(8), LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(o, 0, LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_right(o, PT(2), LV_PART_SCROLLBAR);
    lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_AUTO);
}
