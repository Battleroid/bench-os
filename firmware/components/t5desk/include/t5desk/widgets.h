#pragma once
/* Platinum control kit (Mac OS 8 guideline sizes, drawn at the UI scale; touch areas
 * padded to at least 22 pt). Every control plays "press" on touch and "click" on release.
 * Value changes arrive as LV_EVENT_VALUE_CHANGED on the callback given at creation. */
#include <stdbool.h>
#include "lvgl.h"
#include "t5desk/wm.h"

/* Small glyphs drawn in the object's text color (so a highlighted row can recolor them). */
enum { UI_GLYPH_CHECK, UI_GLYPH_DASH, UI_GLYPH_RIGHT, UI_GLYPH_UPDOWN, UI_GLYPH_UP, UI_GLYPH_DOWN, UI_GLYPH_LEFT,
       UI_GLYPH_DISCLOSE_R, UI_GLYPH_DISCLOSE_D, UI_GLYPH_GRIP_V };
lv_obj_t *ui_glyph(lv_obj_t *parent, int kind, int w_pt, int h_pt);

/* Checkbox: 12 pt box, check mark, mixed state; the label toggles it too. */
lv_obj_t *ui_check(lv_obj_t *parent, const char *text, bool on, lv_event_cb_t cb, void *arg);
bool ui_check_get(lv_obj_t *c);
void ui_check_set(lv_obj_t *c, bool on);
void ui_check_set_mixed(lv_obj_t *c, bool mixed);

/* Radio group: returns the group; ui_radios_get() is the selected index. */
lv_obj_t *ui_radios(lv_obj_t *parent, const char *const *labels, int n, int sel, bool horizontal, lv_event_cb_t cb, void *arg);
int ui_radios_get(lv_obj_t *group);
void ui_radios_set(lv_obj_t *group, int sel);

/* Pop-up menu button: the current item and a double triangle; opens with the current item
 * over the button. Items may carry icons (wm_item_t.icon) or color swatches. The item
 * array is copied. */
lv_obj_t *ui_popup(lv_obj_t *parent, const wm_item_t *items, int n, int sel, int min_w_pt, lv_event_cb_t cb, void *arg);
int ui_popup_get(lv_obj_t *p);
void ui_popup_set(lv_obj_t *p, int sel);

/* Slider: inset groove, lavender indicator (pointed toward the tick marks, or a ridged
 * square), live while dragging; tapping the groove jumps there. */
lv_obj_t *ui_slider(lv_obj_t *parent, int w_pt, int min, int max, int value, int ticks, bool pointed, lv_event_cb_t cb, void *arg);
int ui_slider_get(lv_obj_t *s);
void ui_slider_set(lv_obj_t *s, int value);
void ui_slider_set_range(lv_obj_t *s, int min, int max);

/* Group box (primary: etched, bold title; secondary: 1 pt, plain title). Returns the
 * column that holds the group's controls. */
lv_obj_t *ui_group(lv_obj_t *parent, const char *title, bool secondary);

/* "Label:" right-aligned in a column of label_w_pt, then a slot for the control; returns
 * the slot (a row). ui_caption() adds small text under a control, aligned with the slot. */
lv_obj_t *ui_labeled(lv_obj_t *parent, const char *label, int label_w_pt);
lv_obj_t *ui_caption(lv_obj_t *parent, const char *text, int indent_pt);

/* Tabs: a row of slanted tabs on a beveled pane. panes_out[i] receives each page. */
lv_obj_t *ui_tabs(lv_obj_t *parent, const char *const *names, int n, int sel, lv_obj_t **panes_out);

/* One-line text field: white, framed, lavender focus ring. */
lv_obj_t *ui_field(lv_obj_t *parent, const char *text, int w_pt);
/* A password field: shows bullets, and while it exists key logging (console "keys") hides keys. */
lv_obj_t *ui_secret_field(lv_obj_t *parent, int w_pt);
/* An invisible object that takes typed keys (LV_EVENT_KEY: cb gets lv_event_get_key) for a window
 * with no text field: digits for a calculator, arrows for a game. Focus it in the window's
 * on_focus; it's focused when made. */
lv_obj_t *ui_key_catcher(lv_obj_t *parent, lv_event_cb_t cb, void *arg);
void ui_key_catcher_focus(lv_obj_t *catcher);
extern volatile bool ui_secret_typing;

/* Little arrows (13 x 23 pt): VALUE_CHANGED with an int* +1 / -1 as the event parameter;
 * repeats while held. */
lv_obj_t *ui_little_arrows(lv_obj_t *parent, lv_event_cb_t cb, void *arg);

/* Scrolling view with a Platinum scroll bar (track, ridged thumb, an arrow at each end).
 * Returns the scrollable content object; put children in it. Drag-to-scroll still works. */
lv_obj_t *ui_scrollview(lv_obj_t *parent, bool horizontal_too);

/* Progress bar: 12 pt tall, inset track, lavender fill (0..100). */
lv_obj_t *ui_progress(lv_obj_t *parent, int w_pt);
void ui_progress_set(lv_obj_t *p, int pct);
/* A usage bar: gradient fill for the part in use, a paler one up to the part set aside
 * (both in tenths of a percent; reserved 0 = none). */
lv_obj_t *ui_usage(lv_obj_t *parent, int w_pt);
void ui_usage_set(lv_obj_t *o, int used_permille, int reserved_permille);

/* Push, release and drag sounds for a custom clickable object. */
void ui_sounds(lv_obj_t *o);

/* The Open dialog (opendlg.c): a folder pop-up, the folder's list and Cancel / Open. exts limits the
 * files shown (NULL-terminated, without dots; NULL for all); cb gets the chosen file's path (not on
 * Cancel). app_name: the asking app's, for the menu bar. */
typedef void (*ui_open_cb_t)(const char *path, void *arg);
void ui_open_dialog(const char *title, const char *app_name, const char *start_dir, const char *const *exts, ui_open_cb_t cb, void *arg);
