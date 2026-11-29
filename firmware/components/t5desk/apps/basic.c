// Built-in apps: About, Control Panels, Notes.
#include <stdio.h>
#include <string.h>
#include "t5desk/app.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/wm.h"

/* ---- shared controls ----------------------------------------------------------------- */
static lv_obj_t *section(lv_obj_t *parent, const char *eyebrow)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(c, LV_FLEX_FLOW_COLUMN, 4, 0);
    ui_label(c, eyebrow, T5F_LABEL, C_INK2);
    return c;
}

static lv_obj_t *row(lv_obj_t *parent)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(r, LV_FLEX_FLOW_ROW, 8, 0);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW_WRAP);
    return r;
}

/* segmented control: buttons, one selected (blue) */
typedef struct { lv_obj_t *btn[6]; int n, sel; void (*on)(int); } seg_t;
static void seg_paint(seg_t *s)
{
    for (int i = 0; i < s->n; i++) {
        bool on = i == s->sel;
        lv_obj_set_style_bg_color(s->btn[i], lv_color_hex(on ? C_SEL : 0xe4e4e4), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(s->btn[i], 0), lv_color_hex(on ? C_HI : C_INK), 0);
    }
}
static void seg_click(lv_event_t *e)
{
    seg_t *s = lv_event_get_user_data(e);
    lv_obj_t *b = lv_event_get_target_obj(e);
    for (int i = 0; i < s->n; i++) if (s->btn[i] == b) s->sel = i;
    seg_paint(s);
    plat_sound("click");
    if (s->on) s->on(s->sel);
}
static void seg_free(lv_event_t *e) { lv_free(lv_event_get_user_data(e)); }
static seg_t *segmented(lv_obj_t *parent, const char *const *labels, int n, int sel, void (*on)(int))
{
    seg_t *s = lv_malloc_zeroed(sizeof *s);
    s->n = n; s->sel = sel; s->on = on;
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    ui_flex(r, LV_FLEX_FLOW_ROW, 0, 0);
    lv_obj_add_event_cb(r, seg_free, LV_EVENT_DELETE, s);
    for (int i = 0; i < n; i++) {
        lv_obj_t *b = ui_button(r, labels[i], false, seg_click, s);
        lv_obj_set_style_radius(b, 0, 0);
        if (i) lv_obj_set_style_margin_left(b, -ui_line(), 0);
        s->btn[i] = b;
    }
    seg_paint(s);
    return s;
}

static lv_obj_t *slider(lv_obj_t *parent, int value, lv_event_cb_t cb)
{
    lv_obj_t *sl = lv_slider_create(parent);
    lv_obj_remove_style_all(sl);
    lv_obj_set_size(sl, PT(200), PT(8));
    lv_slider_set_range(sl, 0, 100);
    lv_slider_set_value(sl, value, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(sl, lv_color_hex(C_WELL), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(sl, lv_color_hex(C_INK), LV_PART_MAIN);
    lv_obj_set_style_border_width(sl, ui_hair(), LV_PART_MAIN);
    lv_obj_set_style_bg_color(sl, lv_color_hex(C_SEL), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sl, lv_color_hex(C_FACE), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_border_color(sl, lv_color_hex(C_INK), LV_PART_KNOB);
    lv_obj_set_style_border_width(sl, ui_line(), LV_PART_KNOB);
    lv_obj_set_style_pad_all(sl, PT(5), LV_PART_KNOB);
    lv_obj_set_ext_click_area(sl, PT(10));
    lv_obj_add_event_cb(sl, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return sl;
}

/* ---- About --------------------------------------------------------------------------- */
static void about_open(const char *arg)
{
    (void)arg;
    wm_win_cfg_t c = { .title = "About Bench OS", .x = -1, .w = 320, .h = 170, .app_name = "About" };
    wm_win_t *w = wm_window(&c);
    lv_obj_t *b = wm_content(w);
    ui_flex(b, LV_FLEX_FLOW_ROW, 14, 12);
    wm_icon(b, "bench", 64);
    lv_obj_t *col = lv_obj_create(b);
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    ui_flex(col, LV_FLEX_FLOW_COLUMN, 4, 0);
    ui_label(col, "Bench OS", T5F_HERO, C_INK);
    ui_label(col, "version 0.2.0 \xc2\xb7 M2", T5F_META, C_INK2);
    ui_label(col, "M5Stack Tab5 \xc2\xb7 ESP32-P4", T5F_META, C_INK2);
    ui_label(col, "LVGL 9.6 \xc2\xb7 drivers from tab5os (Apache-2.0)", T5F_META, C_INK2);
    char mem[48];
    snprintf(mem, sizeof mem, "%d windows open", wm_count());
    ui_label(col, mem, T5F_META, C_INK2);
}
static const app_t ABOUT = { "about", "About Bench OS", "bench", about_open, true };
void app_about_register(void) { app_register(&ABOUT); }

/* ---- Control Panels ------------------------------------------------------------------ */
static wm_win_t *s_panels;
static void on_scale(int i)
{
    if (i == plat_setting_get("scale", UI_SCALE_2X)) return;
    plat_setting_set("scale", i);
    ui_set_scale(i);
    desk_restart();
}
static void on_wall(int i) { plat_setting_set("wall", i); wm_set_wallpaper(i); }
static void on_sounds(int i) { plat_setting_set("sounds", i == 0); }
static void on_bright(lv_event_t *e)
{
    int v = lv_slider_get_value(lv_event_get_target_obj(e));
    plat_set_brightness(LV_MAX(5, v));
    plat_setting_set("bright", v);
}
static void on_vol(lv_event_t *e)
{
    int v = lv_slider_get_value(lv_event_get_target_obj(e));
    plat_set_volume(v);
    plat_setting_set("volume", v);
}
static void on_lock(lv_event_t *e) { (void)e; wm_set_touch_lock(true); }
static void panels_closed(wm_win_t *w) { (void)w; s_panels = NULL; }

static void panels_open(const char *arg)
{
    (void)arg;
    if (s_panels) { wm_focus(s_panels); return; }
    wm_win_cfg_t c = { .title = "Control Panels", .x = -1, .w = 330, .h = 300, .resizable = true,
                       .app_name = "Control Panels", .on_close = panels_closed };
    s_panels = wm_window(&c);
    lv_obj_t *b = wm_content(s_panels);
    ui_flex(b, LV_FLEX_FLOW_COLUMN, 10, 10);
    lv_obj_add_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    ui_scrollbar_style(b);

    static const char *const scales[] = { "1\xc3\x97", "1.5\xc3\x97", "2\xc3\x97" };
    lv_obj_t *s = section(b, "ui scale");
    segmented(s, scales, 3, plat_setting_get("scale", UI_SCALE_2X), on_scale);
    ui_label(s, "Applies at once. Open windows close.", T5F_META, C_INK2);

    static const char *const walls[] = { "Classic", "Weave", "Graphite", "Bench" };
    s = section(b, "wallpaper");
    segmented(s, walls, 4, plat_setting_get("wall", 0), on_wall);

    s = section(b, "brightness");
    slider(s, plat_setting_get("bright", 80), on_bright);
    s = section(b, "volume");
    slider(s, plat_setting_get("volume", 60), on_vol);
    static const char *const onoff[] = { "On", "Off" };
    s = section(b, "system sounds");
    segmented(s, onoff, 2, plat_setting_get("sounds", 1) ? 0 : 1, on_sounds);

    s = section(b, "touch lock");
    lv_obj_t *r = row(s);
    ui_button(r, "Lock touch now", false, on_lock, NULL);
    ui_label(r, "Unlock: Ctrl L", T5F_META, C_INK2);
}
static const app_t PANELS = { "panels", "Control Panels", "panels", panels_open, true };
void app_panels_register(void) { app_register(&PANELS); }

/* ---- Notes ----------------------------------------------------------------------------- */
static void notes_resize(wm_win_t *w, int cw, int ch)
{
    lv_obj_t *ta = lv_obj_get_user_data(wm_content(w));
    if (ta) lv_obj_set_size(ta, PT(cw), PT(ch));
}
static void notes_open(const char *arg)
{
    (void)arg;
    wm_win_cfg_t c = { .title = "Notes", .x = -1, .w = 260, .h = 150, .resizable = true, .app_name = "Notes",
                       .on_resize = notes_resize };
    wm_win_t *w = wm_window(&c);
    lv_obj_t *ta = lv_textarea_create(wm_content(w));
    lv_obj_set_style_bg_color(ta, lv_color_hex(C_HI), 0);
    lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(ta, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(ta, ui_line(), 0);
    lv_obj_set_style_radius(ta, 0, 0);
    lv_obj_set_style_pad_all(ta, PT(4), 0);
    lv_obj_set_style_text_font(ta, ui_font(T5F_BODY), 0);
    lv_obj_set_style_text_color(ta, lv_color_hex(C_INK), 0);
    lv_obj_set_style_bg_color(ta, lv_color_hex(C_INK), LV_PART_CURSOR);
    lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, LV_PART_CURSOR);
    lv_obj_set_style_width(ta, PT(1), LV_PART_CURSOR);
    lv_obj_set_style_text_color(ta, lv_color_hex(C_DIM), LV_PART_TEXTAREA_PLACEHOLDER);
    ui_scrollbar_style(ta);
    lv_textarea_set_placeholder_text(ta, "Type on the keyboard...");
    lv_group_t *g = lv_group_get_default();
    if (g) { lv_group_add_obj(g, ta); lv_group_focus_obj(ta); }
    lv_obj_add_state(ta, LV_STATE_FOCUSED);
    /* stash in cfg.user via a fresh config isn't possible after creation: use the content's user data */
    lv_obj_set_user_data(wm_content(w), ta);
    int cw, ch;
    wm_content_size(w, &cw, &ch);
    lv_obj_set_size(ta, PT(cw), PT(ch));
}
static const app_t NOTES = { "notes", "Notes", "doc", notes_open, true };
void app_notes_register(void) { app_register(&NOTES); }
