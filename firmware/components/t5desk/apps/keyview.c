// Keyboard Viewer: a picture of the keyboard; each key you press lights up for a moment, and the
// last one is named underneath. Handy for checking the Tab5 keyboard, and for finding a symbol.
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "t5desk/app.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

typedef struct { const char *cap; uint32_t key; int w; } kc_t;     /* w in quarter keys */
#define KEND { NULL, 0, 0 }
static const kc_t ROW1[] = { { "Esc", LV_KEY_ESC, 5 }, { "1", '1', 4 }, { "2", '2', 4 }, { "3", '3', 4 }, { "4", '4', 4 }, { "5", '5', 4 }, { "6", '6', 4 },
    { "7", '7', 4 }, { "8", '8', 4 }, { "9", '9', 4 }, { "0", '0', 4 }, { "-", '-', 4 }, { "=", '=', 4 }, { "Del", LV_KEY_BACKSPACE, 7 }, KEND };
static const kc_t ROW2[] = { { "Tab", '\t', 6 }, { "Q", 'q', 4 }, { "W", 'w', 4 }, { "E", 'e', 4 }, { "R", 'r', 4 }, { "T", 't', 4 }, { "Y", 'y', 4 },
    { "U", 'u', 4 }, { "I", 'i', 4 }, { "O", 'o', 4 }, { "P", 'p', 4 }, { "[", '[', 4 }, { "]", ']', 4 }, { "\\", '\\', 6 }, KEND };
static const kc_t ROW3[] = { { "Caps", 0, 7 }, { "A", 'a', 4 }, { "S", 's', 4 }, { "D", 'd', 4 }, { "F", 'f', 4 }, { "G", 'g', 4 }, { "H", 'h', 4 },
    { "J", 'j', 4 }, { "K", 'k', 4 }, { "L", 'l', 4 }, { ";", ';', 4 }, { "'", '\'', 4 }, { "Enter", LV_KEY_ENTER, 9 }, KEND };
static const kc_t ROW4[] = { { "Shift", 0, 9 }, { "Z", 'z', 4 }, { "X", 'x', 4 }, { "C", 'c', 4 }, { "V", 'v', 4 }, { "B", 'b', 4 }, { "N", 'n', 4 },
    { "M", 'm', 4 }, { ",", ',', 4 }, { ".", '.', 4 }, { "/", '/', 4 }, { "Shift", 0, 11 }, KEND };
static const kc_t ROW5[] = { { "Ctrl", 0, 6 }, { "Alt", 0, 6 }, { "", ' ', 28 }, { "<", LV_KEY_LEFT, 4 }, { "^", LV_KEY_UP, 4 }, { "v", LV_KEY_DOWN, 4 },
    { ">", LV_KEY_RIGHT, 4 }, KEND };
static const kc_t *const ROWS[] = { ROW1, ROW2, ROW3, ROW4, ROW5 };

#define MAXK 72
static PSRAM_BSS struct {
    wm_win_t *w;
    lv_obj_t *keys[MAXK], *last, *count_lab, *catcher;
    uint32_t code[MAXK], lit_until[MAXK];
    int n, presses;
    lv_timer_t *tick;
} KV;

static const char *key_name(uint32_t k, char *b, size_t n)
{
    switch (k) {
    case LV_KEY_ENTER: return "Enter";
    case LV_KEY_ESC: return "Esc";
    case LV_KEY_BACKSPACE: return "Delete (backspace)";
    case LV_KEY_DEL: return "Forward delete";
    case LV_KEY_LEFT: return "Left arrow";
    case LV_KEY_RIGHT: return "Right arrow";
    case LV_KEY_UP: return "Up arrow";
    case LV_KEY_DOWN: return "Down arrow";
    case LV_KEY_HOME: return "Home";
    case LV_KEY_END: return "End";
    case ' ': return "Space";
    case '\t': return "Tab";
    default:
        if (k >= 32 && k < 127) snprintf(b, n, "\"%c\"  (code %u)", (char)k, (unsigned)k);
        else snprintf(b, n, "key code %u", (unsigned)k);
        return b;
    }
}
static void light(int i, bool on)
{
    lv_obj_set_style_bg_color(KV.keys[i], lv_color_hex(on ? 0x5d5dd0 : 0xf4f4f4), 0);
    lv_obj_t *l = lv_obj_get_child(KV.keys[i], 0);
    if (l) lv_obj_set_style_text_color(l, lv_color_hex(on ? 0xffffff : C_INK), 0);
}
static void on_key(lv_event_t *e)
{
    uint32_t k = lv_event_get_key(e);
    uint32_t base = k < 128 ? (uint32_t)tolower((int)k) : k;
    /* the shifted symbols live on their unshifted keys */
    static const char SH[] = "!@#$%^&*()_+{}|:\"<>?~", UN[] = "1234567890-=[]\\;',./`";
    const char *p = k < 128 ? strchr(SH, (int)k) : NULL;
    if (p && *p) base = (uint32_t)(unsigned char)UN[p - SH];
    for (int i = 0; i < KV.n; i++) if (KV.code[i] && KV.code[i] == base) { light(i, true); KV.lit_until[i] = plat_ms() + 350; }
    char b[48];
    char t[80];
    snprintf(t, sizeof t, "Last key: %s", key_name(k, b, sizeof b));
    lv_label_set_text(KV.last, t);
    KV.presses++;
    snprintf(t, sizeof t, "%d key%s pressed", KV.presses, KV.presses == 1 ? "" : "s");
    lv_label_set_text(KV.count_lab, t);
}
static void tick(lv_timer_t *t)
{
    (void)t;
    for (int i = 0; i < KV.n; i++) if (KV.lit_until[i] && (int32_t)(plat_ms() - KV.lit_until[i]) >= 0) { KV.lit_until[i] = 0; light(i, false); }
}
static void focused(wm_win_t *w) { (void)w; ui_key_catcher_focus(KV.catcher); }
static void closed(wm_win_t *w) { (void)w; lv_timer_delete(KV.tick); memset(&KV, 0, sizeof KV); }
static void keyview_open(const char *arg)
{
    (void)arg;
    if (KV.w) { wm_focus(KV.w); return; }
    wm_win_cfg_t c = { .title = "Keyboard Viewer", .x = -1, .w = 470, .h = 270, .app_name = "Keyboard Viewer", .on_close = closed, .on_focus = focused };
    KV.w = wm_window(&c);
    lv_obj_t *col = lv_obj_create(wm_content(KV.w));
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(col, LV_FLEX_FLOW_COLUMN, 4, 10);
    int unit = PT(450 - 20) / 61;                       /* a quarter key, so the longest row fits */
    lv_obj_t *kb = lv_obj_create(col);
    lv_obj_remove_style_all(kb);
    lv_obj_set_size(kb, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(kb, lv_color_hex(0xc4c4c4), 0);
    lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(kb, PT(4), 0);
    lv_obj_set_style_border_color(kb, lv_color_hex(C_INK2), 0);
    lv_obj_set_style_border_width(kb, ui_hair(), 0);
    ui_flex(kb, LV_FLEX_FLOW_COLUMN, 3, 6);
    for (int r = 0; r < 5; r++) {
        lv_obj_t *row = lv_obj_create(kb);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
        ui_flex(row, LV_FLEX_FLOW_ROW, 3, 0);
        for (const kc_t *k = ROWS[r]; k->cap && KV.n < MAXK; k++) {
            lv_obj_t *b = lv_obj_create(row);
            lv_obj_remove_style_all(b);
            lv_obj_set_size(b, unit * k->w - PT(3), PT(26));
            lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(b, PT(3), 0);
            lv_obj_set_style_border_color(b, lv_color_hex(C_INK2), 0);
            lv_obj_set_style_border_width(b, ui_hair(), 0);
            lv_obj_set_style_border_side(b, LV_BORDER_SIDE_BOTTOM | LV_BORDER_SIDE_RIGHT | LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_LEFT, 0);
            lv_obj_t *l = ui_label(b, k->cap, k->w > 4 ? T5F_META : T5F_BODY, C_INK);
            lv_obj_center(l);
            KV.keys[KV.n] = b;
            KV.code[KV.n] = k->key;
            light(KV.n, false);
            if (!k->key) lv_obj_set_style_bg_color(b, lv_color_hex(0xe0e0e0), 0);
            KV.n++;
        }
    }
    KV.last = ui_label(col, "Press any key.", T5F_UI, C_INK);
    KV.count_lab = ui_label(col, "Shift, Ctrl and Alt show only as part of another key.", T5F_META, C_INK2);
    KV.catcher = ui_key_catcher(col, on_key, NULL);
    KV.tick = lv_timer_create(tick, 50, NULL);
    wm_fit_height(KV.w);
}
static const app_t KEYVIEW = { "keyview", "Keyboard Viewer", "keyboard", keyview_open, APP_ACCESSORY };
void app_keyview_register(void) { app_register(&KEYVIEW); }
