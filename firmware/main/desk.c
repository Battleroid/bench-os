// Desktop shell, first spike: classic wallpaper, menubar, OS 9-style windows
// with pinstriped title bars, close / zoom / collapse boxes, outline dragging,
// and a live strip chart (go/no-go measurement for the window server).
#include <math.h>
#include <stdio.h>
#include "lvgl.h"
#include "esp_log.h"
#include "desk.h"
#include "t5fonts.h"

#define C_DESK   0x34428e
#define C_FACE   0xdedede
#define C_WELL   0xeeeeee
#define C_HI     0xffffff
#define C_SH     0x808080
#define C_BOX    0xc4c4c4
#define C_INK    0x000000
#define C_INK2   0x3a3a3a
#define C_S1     0x1f3fd6
#define C_GRID   0xc6c6c6

static const char *TAG = "desk";

/* UI scale: every layout number below is in points; PT() turns points into pixels.
 * Default 2x (1280 x 720 px = 640 x 360 pt). Bevels and hairlines stay 1 px x scale. */
#define UI_SCALE 2
#define PT(v) ((v) * UI_SCALE)
/* Outline strokes (window frames, box and drag outlines): 1 pt would be 2 px at 2x; Casey asked
 * for slightly heavier lines on the device, so 1.5 pt. */
#define LINE_PX 3
#define TRACE_PX 5
#define SCREEN_W_PT (1280 / UI_SCALE)
#define SCREEN_H_PT (720 / UI_SCALE)
#define FONT_TITLE (&t5f_archivo_700_30)   /* Archivo 82% width */
#define FONT_UI    (&t5f_archivo_600_28)
#define FONT_BODY  (&t5f_archivo_500_24)
#define FONT_LABEL (&t5f_obel_400_20)      /* Obel Mono: labels, numbers, symbols */
#define FONT_VALUE (&t5f_obel_500_40)
static lv_obj_t *s_desk, *s_outline;

/* 1 x 3 pinstripe tile: highlight, shadow, face (tiled into title bars). */
static uint16_t s_stripe_px[3];
static lv_image_dsc_t s_stripe = {
    .header = { .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565, .w = 1, .h = 3, .stride = 2 },
    .data_size = sizeof s_stripe_px,
    .data = (const uint8_t *)s_stripe_px,
};
static uint16_t rgb565(uint32_t c) { return ((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x001F); }

static lv_obj_t *plain(lv_obj_t *parent, int x, int y, int w, int h, uint32_t bg)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, PT(x), PT(y));
    lv_obj_set_size(o, PT(w), PT(h));
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}
static void border(lv_obj_t *o, uint32_t c, int w)
{
    lv_obj_set_style_border_color(o, lv_color_hex(c), 0);
    lv_obj_set_style_border_width(o, w == 1 ? LINE_PX : PT(w), 0);
}
static lv_obj_t *text(lv_obj_t *parent, const char *s, const lv_font_t *f, uint32_t c)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, s);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(c), 0);
    return l;
}
/* Bevel: two 1 px edges inside o. Inset = gray top/left, white bottom/right. */
static void bevel(lv_obj_t *o, bool inset)
{
    int w = lv_obj_get_width(o) / UI_SCALE, h = lv_obj_get_height(o) / UI_SCALE;
    uint32_t tl = inset ? C_SH : C_HI, br = inset ? C_HI : C_SH;
    plain(o, 0, 0, w, 1, tl);
    plain(o, 0, 0, 1, h, tl);
    plain(o, 0, h - 1, w, 1, br);
    plain(o, w - 1, 0, 1, h, br);
}

/* ---- windows ---------------------------------------------------------------------------- */
typedef struct { lv_obj_t *win, *body; int w, h, x, y; bool collapsed, zoomed; } win_t;
#define TB_H  22
#define FRAME 4

static lv_obj_t *box(lv_obj_t *tb, int x, int kind, lv_event_cb_t cb, win_t *w)
{
    lv_obj_t *b = plain(tb, x, 3, 15, 15, C_FACE);
    border(b, C_INK, 1);
    plain(b, 1, 1, 11, 11, C_BOX);
    if (kind == 1) { lv_obj_t *z = plain(b, 1, 1, 6, 6, C_BOX); border(z, C_INK, 1); }
    if (kind == 2) { plain(b, 1, 5, 11, 1, C_INK); plain(b, 1, 7, 11, 1, C_INK); }
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(b, PT(8));           /* 15 pt box, hit area about 31 pt (62 px) */
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, w);
    return b;
}
static void stripes(lv_obj_t *tb, int x, int w)
{
    if (w <= 4) return;
    lv_obj_t *s = plain(tb, x, 5, w, 12, C_FACE);
    lv_obj_set_style_bg_image_src(s, &s_stripe, 0);
    lv_obj_set_style_bg_image_tiled(s, true, 0);
    lv_obj_remove_flag(s, LV_OBJ_FLAG_CLICKABLE);
}
static void win_apply(win_t *w)
{
    int x = w->zoomed ? 0 : w->x, y = w->zoomed ? 20 : w->y;
    int ww = w->zoomed ? SCREEN_W_PT : w->w, hh = w->zoomed ? SCREEN_H_PT - 20 : w->h;
    lv_obj_set_pos(w->win, PT(x), PT(y));
    lv_obj_set_height(w->win, PT(w->collapsed ? TB_H + 2 : hh));
    if (w->collapsed) lv_obj_add_flag(w->body, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(w->body, LV_OBJ_FLAG_HIDDEN);
    (void)ww;   /* width-changing zoom needs a relayout; height-only for this spike */
}
static void on_close(lv_event_t *e) { win_t *w = lv_event_get_user_data(e); lv_obj_delete_async(w->win); }
static void on_zoom(lv_event_t *e) { win_t *w = lv_event_get_user_data(e); w->zoomed = !w->zoomed; w->collapsed = false; win_apply(w); }
static void on_collapse(lv_event_t *e) { win_t *w = lv_event_get_user_data(e); w->collapsed = !w->collapsed; win_apply(w); }

/* Outline drag: a 2 px outline follows the finger; the window moves once, on release. */
static lv_point_t s_grab;
static void on_title(lv_event_t *e)
{
    win_t *w = lv_event_get_user_data(e);
    lv_event_code_t c = lv_event_get_code(e);
    if (c != LV_EVENT_PRESSED && c != LV_EVENT_PRESSING && c != LV_EVENT_RELEASED && c != LV_EVENT_PRESS_LOST) return;
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    if (c == LV_EVENT_PRESSED) {
        lv_obj_move_foreground(w->win);
        s_grab.x = p.x - lv_obj_get_x(w->win);
        s_grab.y = p.y - lv_obj_get_y(w->win);
        lv_obj_set_size(s_outline, lv_obj_get_width(w->win), lv_obj_get_height(w->win));
        lv_obj_set_pos(s_outline, lv_obj_get_x(w->win), lv_obj_get_y(w->win));
        lv_obj_remove_flag(s_outline, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_outline);
    } else if (c == LV_EVENT_PRESSING) {
        int ny = p.y - s_grab.y;
        if (ny < PT(20)) ny = PT(20);
        lv_obj_set_pos(s_outline, p.x - s_grab.x, ny);
    } else {
        /* A tap that didn't move: two within 400 ms on the same window collapse or expand it. */
        static win_t *last_w;
        static uint32_t last_ms;
        lv_obj_add_flag(s_outline, LV_OBJ_FLAG_HIDDEN);
        int dx = (p.x - s_grab.x) - lv_obj_get_x(w->win), dy = (p.y - s_grab.y) - lv_obj_get_y(w->win);
        if (dx * dx + dy * dy < PT(4) * PT(4)) {
            if (last_w == w && lv_tick_elaps(last_ms) < 400) {
                last_w = NULL;
                w->collapsed = !w->collapsed;
                win_apply(w);
            } else {
                last_w = w;
                last_ms = lv_tick_get();
            }
            return;
        }
        last_w = NULL;
        w->x = lv_obj_get_x(s_outline) / UI_SCALE;
        w->y = lv_obj_get_y(s_outline) / UI_SCALE;
        w->zoomed = false;
        win_apply(w);
    }
}

static win_t *window(const char *title, int x, int y, int ww, int hh)
{
    win_t *w = lv_malloc_zeroed(sizeof *w);
    w->x = x; w->y = y; w->w = ww; w->h = hh;
    w->win = plain(s_desk, x, y, ww, hh, C_FACE);
    lv_obj_set_style_border_post(w->win, true, 0);   /* frame drawn over the children, so nothing covers it */
    border(w->win, C_INK, 1);
    lv_obj_t *tb = plain(w->win, 0, 0, ww - 2, TB_H, C_FACE);
    lv_obj_add_flag(tb, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(tb, on_title, LV_EVENT_ALL, w);
    lv_obj_t *t = text(tb, title, FONT_TITLE, C_INK);
    lv_obj_update_layout(t);
    int tw = lv_obj_get_width(t) / UI_SCALE, tx = (ww - 2 - tw) / 2;
    stripes(tb, 26, tx - 8 - 26);
    lv_obj_set_pos(t, PT(tx), PT(1) - 2);
    stripes(tb, tx + tw + 8, ww - 2 - 46 - (tx + tw + 8));
    box(tb, 5, 0, on_close, w);
    box(tb, ww - 2 - 40, 1, on_zoom, w);
    box(tb, ww - 2 - 20, 2, on_collapse, w);
    w->body = plain(w->win, FRAME, TB_H, ww - 2 - 2 * FRAME, hh - TB_H - 2 - FRAME, C_FACE);
    return w;
}

/* ---- live strip chart (spike load) ------------------------------------------------------- */
static lv_obj_t *s_chart;
static lv_chart_series_t *s_ser;
static void strip_tick(lv_timer_t *t)
{
    static float ph;
    (void)t;
    ph += 0.35f;
    lv_chart_set_next_value(s_chart, s_ser, (int32_t)(500 + 380 * sinf(ph) + 60 * sinf(ph * 4.1f)));
}
static void strip_chart(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *lab = text(parent, "LSM6DSOX \xc2\xb7 ACCEL X \xc2\xb7 G \xc2\xb7 LIVE", FONT_LABEL, C_INK2);
    lv_obj_set_pos(lab, PT(x), PT(y));
    lv_obj_t *well = plain(parent, x, y + 14, w, h, C_WELL);
    s_chart = lv_chart_create(well);
    lv_obj_remove_style_all(s_chart);
    lv_obj_set_size(s_chart, PT(w - 4), PT(h - 4));
    lv_obj_set_pos(s_chart, PT(2), PT(2));
    lv_chart_set_type(s_chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(s_chart, 120);
    lv_chart_set_axis_range(s_chart, LV_CHART_AXIS_PRIMARY_Y, 0, 1000);
    lv_chart_set_update_mode(s_chart, LV_CHART_UPDATE_MODE_SHIFT);
    lv_chart_set_div_line_count(s_chart, 5, 0);
    lv_obj_set_style_line_color(s_chart, lv_color_hex(C_GRID), LV_PART_MAIN);
    lv_obj_set_style_line_width(s_chart, PT(1), LV_PART_MAIN);
    lv_obj_set_style_line_width(s_chart, TRACE_PX, LV_PART_ITEMS);
    lv_obj_set_style_size(s_chart, 0, 0, LV_PART_INDICATOR);
    s_ser = lv_chart_add_series(s_chart, lv_color_hex(C_S1), LV_CHART_AXIS_PRIMARY_Y);
    for (int i = 0; i < 120; i++) strip_tick(NULL);
    bevel(well, true);
    lv_timer_create(strip_tick, 100, NULL);           /* 10 Hz */
}

/* ---- desktop ----------------------------------------------------------------------------- */
static void menubar(void)
{
    lv_obj_t *mb = plain(s_desk, 0, 0, SCREEN_W_PT, 20, 0xe8e8e8);
    plain(mb, 0, 19, SCREEN_W_PT, 1, C_INK);
    static const char *items[] = { "File", "Edit", "View", "Window", "Sensors" };
    lv_obj_t *logo = plain(mb, 8, 3, 14, 14, C_S1);
    border(logo, C_INK, 1);
    lv_obj_set_style_radius(logo, PT(3), 0);
    int x = 34;
    for (int i = 0; i < 5; i++) {
        lv_obj_t *l = text(mb, items[i], FONT_UI, C_INK);
        lv_obj_set_pos(l, PT(x), PT(1) - 2);
        lv_obj_update_layout(l);
        x += lv_obj_get_width(l) / UI_SCALE + 14;
    }
    lv_obj_t *app = text(mb, "Dashboards", FONT_UI, C_INK);
    lv_obj_align(app, LV_ALIGN_RIGHT_MID, -PT(8), 0);
}

void desk_create(void)
{
    s_stripe_px[0] = rgb565(0xfafafa);
    s_stripe_px[1] = rgb565(0x8c8c8c);
    s_stripe_px[2] = rgb565(C_FACE);
    lv_obj_t *scr = lv_screen_active();
    lv_obj_clean(scr);
    s_desk = plain(scr, 0, 0, SCREEN_W_PT, SCREEN_H_PT, C_DESK);
    menubar();

    /* 640 x 360 pt desktop at 2x */
    win_t *a = window("Notes", 404, 240, 226, 110);
    win_t *b = window("Air quality", 404, 30, 226, 200);
    win_t *c = window("Bench dashboard", 10, 30, 384, 290);
    strip_chart(c->body, 6, 4, 366, 150);
    /* Notes: a text field the Tab5 keyboard types into (keypad indev on the default group). */
    lv_obj_t *ta = lv_textarea_create(a->body);
    lv_obj_set_pos(ta, PT(4), PT(4));
    lv_obj_set_size(ta, PT(226 - 2 - 2 * FRAME - 8), PT(110 - TB_H - 2 - FRAME - 8));
    lv_obj_set_style_bg_color(ta, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(ta, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(ta, LINE_PX, 0);
    lv_obj_set_style_pad_all(ta, PT(3), 0);
    lv_obj_set_style_text_font(ta, FONT_BODY, 0);
    lv_obj_set_style_text_color(ta, lv_color_hex(C_INK), 0);
    lv_obj_set_style_bg_color(ta, lv_color_hex(C_INK), LV_PART_CURSOR);
    lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, LV_PART_CURSOR);
    lv_obj_set_style_width(ta, PT(1), LV_PART_CURSOR);
    lv_textarea_set_placeholder_text(ta, "Type on the keyboard...");
    lv_group_add_obj(lv_group_get_default(), ta);
    lv_group_focus_obj(ta);
    lv_obj_add_state(ta, LV_STATE_FOCUSED);
    lv_obj_t *m = text(b->body, "CO2   812 ppm\nRH    41.2 %\nVOC   142", FONT_VALUE, C_INK);
    lv_obj_set_pos(m, PT(6), PT(6));

    s_outline = plain(s_desk, 0, 0, 10, 10, 0);
    lv_obj_set_style_bg_opa(s_outline, LV_OPA_TRANSP, 0);
    border(s_outline, C_INK, 1);
    lv_obj_add_flag(s_outline, LV_OBJ_FLAG_HIDDEN);
    ESP_LOGI(TAG, "desktop up: 3 windows, live strip chart at 10 Hz");
}
