// Puzzle: slide the fifteen numbered tiles back into order. Tap a tile next to the gap (or a
// row or column of them in line with it), or use the arrow keys. Counts moves; Shuffle starts over.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "t5desk/app.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

static PSRAM_BSS struct {
    wm_win_t *w;
    lv_obj_t *board, *tiles[16], *moves_lab, *catcher;
    int cell[16];                       /* tile number at each place, 0 = the gap */
    int moves;
    bool won;
} PZ;

static void tile_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int n = (int)(intptr_t)lv_obj_get_user_data(o), t = LV_MAX(1, ui_hair());
    bool odd = ((n - 1) / 4 + (n - 1) % 4) % 2;       /* a checker of two lavenders */
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(odd ? 0xc4c4ee : 0xdcdcf6);
    d.border_color = lv_color_hex(C_INK);
    d.border_width = t;
    d.radius = PT(3);
    lv_draw_rect(l, &d, &a);
    lv_draw_rect_dsc_init(&d);                         /* bevel: light top-left, dark bottom-right */
    d.bg_color = lv_color_hex(0xffffff);
    lv_area_t hi = { a.x1 + 2 * t, a.y1 + 2 * t, a.x2 - 3 * t, a.y1 + 3 * t };
    lv_draw_rect(l, &d, &hi);
    d.bg_color = lv_color_hex(0x8a8ab8);
    lv_area_t sh = { a.x1 + 3 * t, a.y2 - 3 * t, a.x2 - 2 * t, a.y2 - 2 * t };
    lv_draw_rect(l, &d, &sh);
}
static void place(bool anim)
{
    int sz = lv_obj_get_width(PZ.board) / 4;
    for (int p = 0; p < 16; p++) {
        int n = PZ.cell[p];
        if (!n) continue;
        lv_obj_t *t = PZ.tiles[n];
        int x = (p % 4) * sz + PT(2), y = (p / 4) * sz + PT(2);
        if (anim && (lv_obj_get_x(t) != x || lv_obj_get_y(t) != y)) {
            lv_anim_t a;
            lv_anim_init(&a);
            lv_anim_set_var(&a, t);
            lv_anim_set_duration(&a, 90);
            lv_anim_set_values(&a, lv_obj_get_x(t), x);
            lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_x);
            lv_anim_start(&a);
            lv_anim_set_values(&a, lv_obj_get_y(t), y);
            lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_y);
            lv_anim_start(&a);
        } else lv_obj_set_pos(t, x, y);
    }
    char b[32];
    snprintf(b, sizeof b, PZ.won ? "Solved in %d moves!" : "%d moves", PZ.moves);
    lv_label_set_text(PZ.moves_lab, b);
}
static int gap(void) { for (int p = 0; p < 16; p++) if (!PZ.cell[p]) return p; return 15; }
/* slide everything between the gap and p (same row or column) one step toward the gap */
static bool slide_from(int p)
{
    int g = gap();
    if (p == g) return false;
    int step;
    if (p / 4 == g / 4) step = p > g ? 1 : -1;
    else if (p % 4 == g % 4) step = p > g ? 4 : -4;
    else return false;
    for (int q = g; q != p; q += step) PZ.cell[q] = PZ.cell[q + step];
    PZ.cell[p] = 0;
    return true;
}
static bool solved(void) { for (int p = 0; p < 15; p++) if (PZ.cell[p] != p + 1) return false; return true; }
static void moved(void)
{
    PZ.moves++;
    plat_sound("click");
    if (solved()) { PZ.won = true; plat_sound("startup"); }
    place(true);
}
static void on_tile(lv_event_t *e)
{
    if (PZ.won) return;
    int n = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target_obj(e));
    for (int p = 0; p < 16; p++) if (PZ.cell[p] == n) { if (slide_from(p)) moved(); else plat_sound("alert"); break; }
}
static void shuffle(void)
{
    for (int p = 0; p < 16; p++) PZ.cell[p] = (p + 1) % 16;
    int last = -1;
    for (int i = 0; i < 160; i++) {                    /* random legal moves: always solvable */
        int g = gap(), opts[4], n = 0;
        if (g % 4 > 0) opts[n++] = g - 1;
        if (g % 4 < 3) opts[n++] = g + 1;
        if (g / 4 > 0) opts[n++] = g - 4;
        if (g / 4 < 3) opts[n++] = g + 4;
        int p;
        do p = opts[rand() % n]; while (p == last && n > 1);
        slide_from(p);
        last = g;
    }
    if (solved()) slide_from(gap() - 1);
    PZ.moves = 0;
    PZ.won = false;
    place(false);
}
static void on_shuffle(lv_event_t *e) { (void)e; shuffle(); }
static void on_key(lv_event_t *e)
{
    if (PZ.won) return;
    uint32_t k = lv_event_get_key(e);
    int g = gap(), p = -1;
    if (k == LV_KEY_LEFT && g % 4 < 3) p = g + 1;      /* the tile right of the gap moves left */
    else if (k == LV_KEY_RIGHT && g % 4 > 0) p = g - 1;
    else if (k == LV_KEY_UP && g / 4 < 3) p = g + 4;
    else if (k == LV_KEY_DOWN && g / 4 > 0) p = g - 4;
    if (p >= 0 && slide_from(p)) moved();
}
static void focused(wm_win_t *w) { (void)w; ui_key_catcher_focus(PZ.catcher); }
static void closed(wm_win_t *w) { (void)w; memset(&PZ, 0, sizeof PZ); }
static void puzzle_open(const char *arg)
{
    (void)arg;
    if (PZ.w) { wm_focus(PZ.w); return; }
    wm_win_cfg_t c = { .title = "Puzzle", .x = -1, .w = 250, .h = 310, .app_name = "Puzzle", .on_close = closed, .on_focus = focused };
    PZ.w = wm_window(&c);
    lv_obj_t *col = lv_obj_create(wm_content(PZ.w));
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(col, LV_FLEX_FLOW_COLUMN, 8, 10);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    PZ.board = lv_obj_create(col);
    lv_obj_remove_style_all(PZ.board);
    lv_obj_set_size(PZ.board, PT(212), PT(212));
    lv_obj_set_style_bg_color(PZ.board, lv_color_hex(0x6e695f), 0);
    lv_obj_set_style_bg_opa(PZ.board, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(PZ.board, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(PZ.board, ui_hair(), 0);
    lv_obj_remove_flag(PZ.board, LV_OBJ_FLAG_SCROLLABLE);
    ui_bevel(PZ.board, true);
    int sz = PT(212) / 4 - PT(4);
    for (int n = 1; n < 16; n++) {
        lv_obj_t *t = lv_obj_create(PZ.board);
        lv_obj_remove_style_all(t);
        lv_obj_set_size(t, sz, sz);
        lv_obj_set_user_data(t, (void *)(intptr_t)n);
        lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(t, tile_draw, LV_EVENT_DRAW_MAIN, NULL);
        lv_obj_add_event_cb(t, on_tile, LV_EVENT_PRESSED, NULL);
        char b[4];
        snprintf(b, sizeof b, "%d", n);
        lv_obj_t *l = ui_label(t, b, T5F_VALUE, C_INK);
        lv_obj_center(l);
        PZ.tiles[n] = t;
    }
    lv_obj_t *br = lv_obj_create(col);
    lv_obj_remove_style_all(br);
    lv_obj_set_size(br, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(br, LV_FLEX_FLOW_ROW, 8, 0);
    lv_obj_set_flex_align(br, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    PZ.moves_lab = ui_label(br, "", T5F_BODY, C_INK);
    ui_button(br, "Shuffle", true, on_shuffle, NULL);
    PZ.catcher = ui_key_catcher(col, on_key, NULL);
    srand(plat_ms() ^ 0x9e37);
    lv_obj_update_layout(PZ.board);
    shuffle();
    wm_fit_height(PZ.w);
}
static const app_t PUZZLE = { "puzzle", "Puzzle", "puzzle", puzzle_open, APP_ACCESSORY };
void app_puzzle_register(void) { app_register(&PUZZLE); }
