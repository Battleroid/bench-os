// Sticky Notes: small coloured notes that stay on the desktop. Each is its own window with a
// Note menu (New Note, the colours, Delete Note); they're saved as you type, in /data/stickies, and
// all come back when the app opens.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "t5desk/app.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

#define MAXN 12
#define DIR_DEV "/data/stickies"
static const uint32_t COLORS[] = { 0xfff27a, 0xffc4dc, 0xbfe4ff, 0xc8f0b4, 0xe2cdf7, 0xf0f0f0 };
static const char *const CNAMES[] = { "Yellow", "Pink", "Blue", "Green", "Purple", "Grey" };

typedef struct {
    wm_win_t *w;
    lv_obj_t *ta;
    int id, color;
    lv_timer_t *save;
    wm_item_t items[10];
    wm_menu_t menu;
} note_t;
static PSRAM_BSS note_t N[MAXN];

static void path_of(int id, char *real, size_t n)
{
    char dev[64];
    snprintf(dev, sizeof dev, DIR_DEV "/note%d.txt", id);
    plat_path(dev, real, n);
}
static void save_now(note_t *t)
{
    if (!t->w) return;
    char real[200];
    plat_path(DIR_DEV, real, sizeof real);
    plat_mkdir(real);
    path_of(t->id, real, sizeof real);
    FILE *f = fopen(real, "w");
    if (!f) return;
    fprintf(f, "color=%d\n%s", t->color, lv_textarea_get_text(t->ta));
    fclose(f);
}
static void save_tick(lv_timer_t *tm) { note_t *t = lv_timer_get_user_data(tm); lv_timer_pause(tm); save_now(t); }
static void changed(lv_event_t *e)                      /* save a second after the typing stops */
{
    note_t *t = lv_event_get_user_data(e);
    lv_timer_reset(t->save);
    lv_timer_resume(t->save);
}
static void paint(note_t *t)
{
    lv_obj_t *c = wm_content(t->w);
    lv_obj_set_style_bg_color(c, lv_color_hex(COLORS[t->color]), 0);
    lv_obj_set_style_bg_color(t->ta, lv_color_hex(COLORS[t->color]), 0);
    wm_set_tb_color(t->w, COLORS[t->color]);
    for (int i = 0; i < 6; i++) t->items[2 + i].checked = i == t->color;
}
static note_t *slot_of(wm_win_t *w) { for (int i = 0; i < MAXN; i++) if (N[i].w == w) return &N[i]; return NULL; }
static void note_closed(wm_win_t *w)
{
    note_t *t = slot_of(w);
    if (!t) return;
    save_now(t);
    lv_timer_delete(t->save);
    memset(t, 0, sizeof *t);
}
static void open_note(int id, int color, const char *text);
static int next_id(void)
{
    int best = 1;
    char real[200];
    plat_path(DIR_DEV, real, sizeof real);
    DIR *d = opendir(real);
    struct dirent *de;
    while (d && (de = readdir(d))) { int k; if (sscanf(de->d_name, "note%d.txt", &k) == 1 && k >= best) best = k + 1; }
    if (d) closedir(d);
    for (int i = 0; i < MAXN; i++) if (N[i].w && N[i].id >= best) best = N[i].id + 1;
    return best;
}
static void act_new(void *a) { (void)a; open_note(next_id(), rand() % 5, ""); }
static void act_color(void *a)
{
    intptr_t v = (intptr_t)a;
    note_t *t = &N[v >> 8];
    t->color = (int)(v & 0xff);
    paint(t);
    save_now(t);
}
static void delete_answer(int b, void *arg)
{
    note_t *t = arg;
    if (b != 1 || !t->w) return;
    char real[200];
    path_of(t->id, real, sizeof real);
    wm_win_t *w = t->w;
    lv_textarea_set_text(t->ta, "");
    t->w = NULL;                                   /* so closing doesn't save it again */
    remove(real);
    lv_timer_delete(t->save);
    memset(t, 0, sizeof *t);
    wm_close(w);
}
static void act_delete(void *a)
{
    note_t *t = a;
    if (!lv_textarea_get_text(t->ta)[0]) { delete_answer(1, t); return; }
    static const char *const b[] = { "Cancel", "Delete" };
    wm_alert_kind(WM_CAUTION, "Delete this note?", "Its text is thrown away.", b, 2, 0, delete_answer, t);
}
static void note_key(wm_win_t *w, uint32_t key, uint8_t mods) { (void)w; (void)mods; if (key == 'n' || key == 'N') act_new(NULL); }   /* Ctrl N */
static void note_focused(wm_win_t *w)
{
    note_t *t = slot_of(w);
    lv_group_t *g = lv_group_get_default();
    if (t && g) lv_group_focus_obj(t->ta);
}
static void open_note(int id, int color, const char *text)
{
    note_t *t = NULL;
    for (int i = 0; i < MAXN; i++) if (!N[i].w) { t = &N[i]; break; }
    if (!t) {
        static const char *const ok[] = { "OK" };
        wm_alert_kind(WM_NOTE, "That's a lot of notes.", "Twelve at once is the most; delete one to make room.", ok, 1, 0, NULL, NULL);
        return;
    }
    int idx = (int)(t - N);
    t->id = id;
    t->color = LV_CLAMP(0, color, 5);
    int n = 0;
    t->items[n++] = (wm_item_t){ .label = "New Note", .shortcut = "Ctrl N", .fn = act_new };
    t->items[n++] = (wm_item_t){ 0 };
    for (int i = 0; i < 6; i++)
        t->items[n++] = (wm_item_t){ .label = CNAMES[i], .fn = act_color, .arg = (void *)(intptr_t)(idx << 8 | i), .swatch = WM_SWATCH(COLORS[i]) };
    t->items[n++] = (wm_item_t){ 0 };
    t->items[n++] = (wm_item_t){ .label = "Delete Note...", .fn = act_delete, .arg = t };
    t->menu = (wm_menu_t){ "Note", t->items, n };
    wm_win_cfg_t c = { .title = "", .x = -1, .w = 210, .h = 170, .resizable = true, .app_name = "Sticky Notes",
                       .menus = &t->menu, .menu_count = 1, .on_close = note_closed, .on_focus = note_focused, .on_key = note_key,
                       .tb_color = COLORS[LV_CLAMP(0, color, 5)] };
    t->w = wm_window(&c);
    lv_obj_t *ct = wm_content(t->w);
    lv_obj_set_style_bg_opa(ct, LV_OPA_COVER, 0);
    t->ta = lv_textarea_create(ct);
    lv_obj_remove_style_all(t->ta);
    lv_obj_set_size(t->ta, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_pad_all(t->ta, PT(6), 0);
    lv_obj_set_style_bg_opa(t->ta, LV_OPA_COVER, 0);
    lv_obj_set_style_text_font(t->ta, ui_font(T5F_BODY), 0);
    lv_obj_set_style_text_color(t->ta, lv_color_hex(C_INK), 0);
    lv_obj_set_style_bg_color(t->ta, lv_color_hex(C_INK), LV_PART_CURSOR);
    lv_obj_set_style_bg_opa(t->ta, LV_OPA_COVER, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_width(t->ta, LV_MAX(1, PT(1)), LV_PART_CURSOR);
    lv_textarea_set_placeholder_text(t->ta, "Type a note...");
    lv_textarea_set_text(t->ta, text);
    t->save = lv_timer_create(save_tick, 1000, t);
    lv_timer_pause(t->save);
    lv_obj_add_event_cb(t->ta, changed, LV_EVENT_VALUE_CHANGED, t);
    lv_group_t *g = lv_group_get_default();
    if (g) { lv_group_add_obj(g, t->ta); lv_group_focus_obj(t->ta); }
    paint(t);
}
static void sticky_open(const char *arg)
{
    (void)arg;
    for (int i = 0; i < MAXN; i++) if (N[i].w) { wm_focus(N[i].w); return; }     /* already out: bring one forward */
    char real[200];
    plat_path(DIR_DEV, real, sizeof real);
    DIR *d = opendir(real);
    struct dirent *de;
    int opened = 0;
    while (d && (de = readdir(d)) && opened < MAXN) {
        int id;
        if (sscanf(de->d_name, "note%d.txt", &id) != 1) continue;
        char p[220];
        path_of(id, p, sizeof p);
        FILE *f = fopen(p, "r");
        if (!f) continue;
        static char buf[2048];
        int color = 0;
        if (fscanf(f, "color=%d\n", &color) != 1) color = 0;
        size_t k = fread(buf, 1, sizeof buf - 1, f);
        buf[k] = 0;
        fclose(f);
        open_note(id, color, buf);
        opened++;
    }
    if (d) closedir(d);
    if (!opened) open_note(next_id(), 0, "");
}
static const app_t STICKY = { "sticky", "Sticky Notes", "sticky", sticky_open, APP_ACCESSORY };
void app_sticky_register(void) { app_register(&STICKY); }
