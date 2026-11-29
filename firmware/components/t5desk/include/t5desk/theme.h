#pragma once
/* Desktop theme: colors, UI scale, fonts and drawing helpers. Every size in the desktop's
 * API is in points; PT() turns points into pixels at the current scale (default 2x). */
#include <stdbool.h>
#include "lvgl.h"
#include "t5fonts.h"

#define C_DESK   0x34428e
#define C_FACE   0xdedede
#define C_WELL   0xeeeeee
#define C_HI     0xffffff
#define C_SH     0x808080
#define C_SH2    0x404040
#define C_BOX    0xc4c4c4
#define C_INK    0x000000
#define C_INK2   0x3a3a3a
#define C_DIM    0x7a7a7a
#define C_MENU   0xf2f2f2
#define C_BAR    0xe8e8e8
#define C_NOTE   0xffffcc
#define C_SEL    0x1f3fd6
#define C_THUMB  0x9a9aff
#define C_S1     0x1f3fd6
#define C_S2     0x7b3fa8
#define C_S3     0x6e695f
#define C_S4     0xb07d00
#define C_GRID   0xc6c6c6
#define C_OK     0x0b7a5c
#define C_WARN   0x8a5200
#define C_DOWN   0xc42d16

enum { UI_SCALE_1X, UI_SCALE_15X, UI_SCALE_2X };
extern int ui_scale_q;            /* scale x 2: 2, 3 or 4 */
extern int ui_scale_idx;          /* UI_SCALE_* */

static inline int PT(int v) { return v * ui_scale_q / 2; }
static inline int PX2PT(int px) { return px * 2 / ui_scale_q; }
/* Frame strokes: 1 px at 1x, 2 px at 1.5x, 3 px at 2x (heavier than 1 pt on purpose). */
static inline int ui_line(void) { return ui_scale_q == 2 ? 1 : ui_scale_q == 3 ? 2 : 3; }
/* Hairlines and bevels: whole pixels, 1 pt rounded down. */
static inline int ui_hair(void) { return ui_scale_q / 2; }

void ui_set_scale(int idx);
int ui_screen_w(void);            /* points */
int ui_screen_h(void);
const lv_font_t *ui_font(int role);   /* T5F_TITLE ... T5F_HERO */

/* Objects (positions and sizes in points; pass -1 for size to leave it to layout). */
lv_obj_t *ui_box(lv_obj_t *parent, int x, int y, int w, int h, uint32_t bg);
lv_obj_t *ui_label(lv_obj_t *parent, const char *text, int role, uint32_t color);
void ui_frame(lv_obj_t *o, uint32_t color);          /* frame stroke border, drawn over children */
void ui_bevel(lv_obj_t *o, bool inset);              /* 3D edge that follows the object's size */
lv_obj_t *ui_well(lv_obj_t *parent);                 /* inset plot/field well */
lv_obj_t *ui_button(lv_obj_t *parent, const char *text, bool is_default, lv_event_cb_t cb, void *arg);
void ui_flex(lv_obj_t *o, lv_flex_flow_t flow, int gap_pt, int pad_pt);
void ui_scrollbar_style(lv_obj_t *o);                /* lavender thumb scrollbars */
lv_color_t ui_c(uint32_t hex);
