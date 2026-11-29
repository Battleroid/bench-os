// Calculator: a desk accessory with an LCD and a Platinum keypad. Taps or the keyboard (digits,
// + - * / . Enter or =, Esc clears, Backspace rubs out). Immediate execution, like a pocket one.
#include <math.h>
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
    lv_obj_t *lcd, *op_lab, *keys;
    char entry[24];            /* what's being typed, "" = showing acc */
    double acc;
    char op;                   /* pending: + - * / or 0 */
    bool error;
} C;

static void show_num(double v)
{
    char b[32];
    if (!isfinite(v)) { C.error = true; lv_label_set_text(C.lcd, "Error"); return; }
    if (fabs(v) >= 1e12 || (fabs(v) < 1e-9 && v != 0)) snprintf(b, sizeof b, "%.6g", v);
    else {
        snprintf(b, sizeof b, "%.10f", v);                     /* trim the zeros a fixed format leaves */
        char *d = strchr(b, '.');
        if (d) { char *e = b + strlen(b) - 1; while (e > d && *e == '0') *e-- = 0; if (e == d) *e = 0; }
    }
    if (!strcmp(b, "-0")) snprintf(b, sizeof b, "0");
    lv_label_set_text(C.lcd, b);
}
static double cur(void) { return C.entry[0] ? atof(C.entry) : C.acc; }
static void paint(void)
{
    if (C.error) return;
    if (C.entry[0]) lv_label_set_text(C.lcd, C.entry); else show_num(C.acc);
    char o[2] = { C.op == '*' ? 'x' : C.op, 0 };
    lv_label_set_text(C.op_lab, C.op ? o : "");
}
static void apply(void)
{
    double b = atof(C.entry);
    switch (C.op) {
    case '+': C.acc += b; break;
    case '-': C.acc -= b; break;
    case '*': C.acc *= b; break;
    case '/': if (b == 0) { C.error = true; } else C.acc /= b; break;
    default: C.acc = b; break;
    }
}
static void press(char k)
{
    if (C.error && k != 'C') return;                          /* after "Error" only Clear works */
    if ((k >= '0' && k <= '9') || k == '.') {
        size_t n = strlen(C.entry);
        if (n >= 14 || (k == '.' && strchr(C.entry, '.'))) { plat_sound("alert"); return; }
        if (!n && k == '.') { strcpy(C.entry, "0."); }
        else if (n == 1 && C.entry[0] == '0' && k != '.') C.entry[0] = k;
        else { C.entry[n] = k; C.entry[n + 1] = 0; }
    } else if (k == '+' || k == '-' || k == '*' || k == '/') {
        if (C.entry[0]) { apply(); C.entry[0] = 0; }
        C.op = k;
    } else if (k == '=') {
        if (C.entry[0]) { apply(); C.entry[0] = 0; }
        C.op = 0;
    } else if (k == 'C') {
        if (C.entry[0] && !C.error) C.entry[0] = 0;          /* first Clear: the entry; second: everything */
        else { C.acc = 0; C.op = 0; C.entry[0] = 0; C.error = false; }
    } else if (k == 'n') {                                    /* change sign */
        if (C.entry[0]) {
            if (C.entry[0] == '-') memmove(C.entry, C.entry + 1, strlen(C.entry));
            else if (strlen(C.entry) < 15) { memmove(C.entry + 1, C.entry, strlen(C.entry) + 1); C.entry[0] = '-'; }
        } else C.acc = -C.acc;
    } else if (k == '%') {
        double v = cur() / 100.0;
        if (C.op == '+' || C.op == '-') v *= C.acc;           /* 200 + 10% = 220 */
        snprintf(C.entry, sizeof C.entry, "%.10g", v);
    } else if (k == 'b') {
        size_t n = strlen(C.entry);
        if (n) C.entry[n - 1] = 0;
    }
    if (C.error) { lv_label_set_text(C.lcd, "Error"); lv_label_set_text(C.op_lab, ""); return; }
    paint();
}
static void on_btn(lv_event_t *e) { press((char)(intptr_t)lv_event_get_user_data(e)); }
static void on_key(lv_event_t *e)
{
    uint32_t k = lv_event_get_key(e);
    if (k == LV_KEY_ENTER || k == '\r' || k == '\n') k = '=';
    else if (k == LV_KEY_ESC || k == 'c' || k == 'C') k = 'C';
    else if (k == LV_KEY_BACKSPACE || k == LV_KEY_DEL) k = 'b';
    else if (k == 'x' || k == 'X') k = '*';
    if (strchr("0123456789.+-*/=Cb%", (int)k)) press((char)k);
}
static lv_obj_t *s_catch;
static void focused(wm_win_t *w) { (void)w; ui_key_catcher_focus(s_catch); }
static void closed(wm_win_t *w) { (void)w; memset(&C, 0, sizeof C); s_catch = NULL; }

static void calc_open(const char *arg)
{
    (void)arg;
    if (C.w) { wm_focus(C.w); return; }
    wm_win_cfg_t c = { .title = "Calculator", .x = -1, .w = 236, .h = 300, .app_name = "Calculator", .on_close = closed, .on_focus = focused };
    C.w = wm_window(&c);
    lv_obj_t *col = lv_obj_create(wm_content(C.w));
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(col, LV_FLEX_FLOW_COLUMN, 8, 10);
    /* the LCD: a recessed greenish panel, the pending operator on its left */
    lv_obj_t *lcd = lv_obj_create(col);
    lv_obj_remove_style_all(lcd);
    lv_obj_set_size(lcd, LV_PCT(100), PT(40));
    lv_obj_set_style_bg_color(lcd, lv_color_hex(0xc8d4bc), 0);
    lv_obj_set_style_bg_opa(lcd, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(lcd, lv_color_hex(C_INK2), 0);
    lv_obj_set_style_border_width(lcd, ui_hair(), 0);
    lv_obj_set_style_pad_hor(lcd, PT(8), 0);
    ui_bevel(lcd, true);
    C.op_lab = ui_label(lcd, "", T5F_LABEL, C_INK2);
    lv_obj_align(C.op_lab, LV_ALIGN_LEFT_MID, 0, 0);
    C.lcd = ui_label(lcd, "0", T5F_VALUE, C_INK);
    lv_obj_align(C.lcd, LV_ALIGN_RIGHT_MID, 0, 0);
    /* the keys, four to a row */
    static const char *const LAB[] = { "C", "+/-", "%", "/", "7", "8", "9", "x", "4", "5", "6", "-", "1", "2", "3", "+", "0", ".", "=" };
    static const char KEY[] = { 'C', 'n', '%', '/', '7', '8', '9', '*', '4', '5', '6', '-', '1', '2', '3', '+', '0', '.', '=' };
    C.keys = lv_obj_create(col);
    lv_obj_remove_style_all(C.keys);
    lv_obj_set_size(C.keys, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(C.keys, LV_FLEX_FLOW_ROW_WRAP, 6, 0);
    lv_obj_set_style_pad_row(C.keys, PT(6), 0);
    for (int i = 0; i < 19; i++) {
        bool op = strchr("/x-+=", LAB[i][0]) && LAB[i][1] == 0;
        lv_obj_t *b = ui_button(C.keys, LAB[i], KEY[i] == '=', on_btn, (void *)(intptr_t)KEY[i]);
        int wpt = KEY[i] == '0' ? 94 : 44;                      /* 0 is two keys wide */
        lv_obj_set_style_min_width(b, PT(wpt), 0);
        lv_obj_set_width(b, PT(wpt));
        lv_obj_set_height(b, PT(30));
        if (op) lv_obj_set_style_bg_color(b, lv_color_hex(0xd2d2ec), 0);
    }
    s_catch = ui_key_catcher(col, on_key, NULL);
    wm_fit_height(C.w);
}
static const app_t CALC = { "calc", "Calculator", "calc", calc_open, APP_ACCESSORY };
void app_calc_register(void) { app_register(&CALC); }
