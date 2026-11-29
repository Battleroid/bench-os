// Calendar: a month at a time, today ringed, the chosen day spelled out under it. Little arrows
// step the month; Today comes back. Keyboard: left/right step a day, up/down a week.
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "t5desk/app.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

static const char *const MON[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
static const char *const DAYN[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
static PSRAM_BSS struct {
    wm_win_t *w;
    lv_obj_t *title, *grid, *cells[42], *chosen, *catcher;
    int y, m, d;                       /* the chosen day */
    int ty, tm, td;                    /* today */
} CA;

static int days_in(int y, int m) { static const int D[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 }; return m == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0) ? 29 : D[m - 1]; }
static int weekday(int y, int m, int d) { struct tm t = { .tm_year = y - 1900, .tm_mon = m - 1, .tm_mday = d, .tm_hour = 12 }; mktime(&t); return t.tm_wday; }
static void paint(void)
{
    char b[48];
    snprintf(b, sizeof b, "%s %d", MON[CA.m - 1], CA.y);
    lv_label_set_text(CA.title, b);
    int first = weekday(CA.y, CA.m, 1), n = days_in(CA.y, CA.m);
    for (int i = 0; i < 42; i++) {
        lv_obj_t *c = CA.cells[i];
        int d = i - first + 1;
        lv_obj_t *l = lv_obj_get_child(c, 0);
        bool in = d >= 1 && d <= n;
        if (in) { snprintf(b, sizeof b, "%d", d); lv_label_set_text(l, b); } else lv_label_set_text(l, "");
        bool today = in && CA.y == CA.ty && CA.m == CA.tm && d == CA.td, chosen = in && d == CA.d;
        lv_obj_set_style_bg_opa(c, chosen ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(c, today ? PT(2) : 0, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(chosen ? 0xffffff : (i % 7 == 0 ? 0xc42d16 : C_INK)), 0);
        lv_obj_set_user_data(c, (void *)(intptr_t)(in ? d : 0));
        if (in) lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE); else lv_obj_remove_flag(c, LV_OBJ_FLAG_CLICKABLE);
    }
    int wd = weekday(CA.y, CA.m, CA.d);
    snprintf(b, sizeof b, "%s, %s %d, %d%s", DAYN[wd], MON[CA.m - 1], CA.d, CA.y, CA.y == CA.ty && CA.m == CA.tm && CA.d == CA.td ? " (today)" : "");
    lv_label_set_text(CA.chosen, b);
}
static void step_month(int dir)
{
    CA.m += dir;
    if (CA.m < 1) { CA.m = 12; CA.y--; }
    if (CA.m > 12) { CA.m = 1; CA.y++; }
    CA.d = LV_MIN(CA.d, days_in(CA.y, CA.m));
    paint();
}
static void step_day(int dir)
{
    struct tm t = { .tm_year = CA.y - 1900, .tm_mon = CA.m - 1, .tm_mday = CA.d + dir, .tm_hour = 12 };
    mktime(&t);
    CA.y = t.tm_year + 1900; CA.m = t.tm_mon + 1; CA.d = t.tm_mday;
    paint();
}
static void on_prev(lv_event_t *e) { (void)e; step_month(-1); }
static void on_next(lv_event_t *e) { (void)e; step_month(1); }
static void on_today(lv_event_t *e) { (void)e; CA.y = CA.ty; CA.m = CA.tm; CA.d = CA.td; paint(); }
static void on_cell(lv_event_t *e) { int d = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target_obj(e)); if (d) { CA.d = d; paint(); } }
static void on_key(lv_event_t *e)
{
    uint32_t k = lv_event_get_key(e);
    if (k == LV_KEY_LEFT) step_day(-1);
    else if (k == LV_KEY_RIGHT) step_day(1);
    else if (k == LV_KEY_UP) step_day(-7);
    else if (k == LV_KEY_DOWN) step_day(7);
    else if (k == 't' || k == 'T') on_today(NULL);
}
static void focused(wm_win_t *w) { (void)w; ui_key_catcher_focus(CA.catcher); }
static void closed(wm_win_t *w) { (void)w; memset(&CA, 0, sizeof CA); }
static void calendar_open(const char *arg)
{
    (void)arg;
    if (CA.w) { wm_focus(CA.w); return; }
    int h, mi;
    if (!plat_time_local(&CA.ty, &CA.tm, &CA.td, &h, &mi)) { CA.ty = 2026; CA.tm = 1; CA.td = 1; }
    CA.y = CA.ty; CA.m = CA.tm; CA.d = CA.td;
    wm_win_cfg_t c = { .title = "Calendar", .x = -1, .w = 330, .h = 330, .app_name = "Calendar", .on_close = closed, .on_focus = focused };
    CA.w = wm_window(&c);
    lv_obj_t *col = lv_obj_create(wm_content(CA.w));
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(col, LV_FLEX_FLOW_COLUMN, 6, 10);
    lv_obj_t *top = lv_obj_create(col);
    lv_obj_remove_style_all(top);
    lv_obj_set_size(top, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(top, LV_FLEX_FLOW_ROW, 6, 0);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *pb = ui_button(top, "<", false, on_prev, NULL);
    lv_obj_set_style_min_width(pb, PT(34), 0);
    CA.title = ui_label(top, "", T5F_UI, C_INK);
    lv_obj_set_flex_grow(CA.title, 1);
    lv_obj_set_style_text_align(CA.title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *nb = ui_button(top, ">", false, on_next, NULL);
    lv_obj_set_style_min_width(nb, PT(34), 0);
    /* the grid: a row of day initials, then six weeks */
    CA.grid = lv_obj_create(col);
    lv_obj_remove_style_all(CA.grid);
    lv_obj_set_size(CA.grid, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(CA.grid, lv_color_hex(C_HI), 0);
    lv_obj_set_style_bg_opa(CA.grid, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(CA.grid, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(CA.grid, ui_hair(), 0);
    ui_flex(CA.grid, LV_FLEX_FLOW_ROW_WRAP, 0, 4);
    static const char *const INI[] = { "S", "M", "T", "W", "T", "F", "S" };
    for (int i = 0; i < 7; i++) {
        lv_obj_t *l = ui_label(CA.grid, INI[i], T5F_LABEL, i ? C_INK2 : 0xc42d16);
        lv_obj_set_width(l, LV_PCT(14));
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    }
    for (int i = 0; i < 42; i++) {
        lv_obj_t *cl = lv_obj_create(CA.grid);
        lv_obj_remove_style_all(cl);
        lv_obj_set_size(cl, LV_PCT(14), PT(26));
        lv_obj_set_style_bg_color(cl, lv_color_hex(0x5d5dd0), 0);
        lv_obj_set_style_border_color(cl, lv_color_hex(0xc42d16), 0);
        lv_obj_set_style_radius(cl, PT(4), 0);
        lv_obj_add_event_cb(cl, on_cell, LV_EVENT_CLICKED, NULL);
        lv_obj_t *l = ui_label(cl, "", T5F_BODY, C_INK);
        lv_obj_center(l);
        CA.cells[i] = cl;
    }
    lv_obj_t *br = lv_obj_create(col);
    lv_obj_remove_style_all(br);
    lv_obj_set_size(br, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(br, LV_FLEX_FLOW_ROW, 8, 0);
    lv_obj_set_flex_align(br, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    CA.chosen = ui_label(br, "", T5F_BODY, C_INK);
    ui_button(br, "Today", false, on_today, NULL);
    CA.catcher = ui_key_catcher(col, on_key, NULL);
    paint();
    wm_fit_height(CA.w);
}
static const app_t CALENDAR = { "calendar", "Calendar", "calendar", calendar_open, APP_ACCESSORY };
void app_calendar_register(void) { app_register(&CALENDAR); }
