// Dashboards: windows of chart panes over the sensor channels. Several dashboards can be
// open at once; each can be saved to /data/dash/<name>.dash and opened again.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "t5desk/app.h"
#include "t5desk/pchart.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/tsdb.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

#define MAXP 4
enum { LAY_ONE, LAY_COLS, LAY_ROWS, LAY_GRID, LAY_TOP2, LAY_N };
static const char *const LAY_NAMES[LAY_N] = { "One pane", "Two side by side", "Two stacked", "Four (2 x 2)", "One over two" };
static const int LAY_PANES[LAY_N] = { 1, 2, 2, 4, 3 };
static const uint32_t WINDOWS[] = { 60, 600, 3600, 86400 };
static const char *const WIN_NAMES[] = { "Last minute", "Last 10 minutes", "Last hour", "Last 24 hours" };

typedef struct dash {
    wm_win_t *win;
    lv_obj_t *bar, *area, *pane[MAXP], *chart[MAXP], *split_v, *split_h, *winpop;
    pc_cfg_t cfg[MAXP];
    int layout, sel, win_idx;
    float fx, fy;
    char name[40];
    int link;
} dash_t;

static int s_count;

static void layout_panes(dash_t *d);

/* ---- persistence ------------------------------------------------------------------------ */
static void dash_path(const char *name, char *out, size_t n)
{
    char v[96];
    snprintf(v, sizeof v, "/data/dash/%s.dash", name);
    plat_path(v, out, n);
}

static void dash_save(dash_t *d)
{
    char dir[128], path[160];
    plat_path("/data/dash", dir, sizeof dir);
    plat_mkdir(dir);
    dash_path(d->name, path, sizeof path);
    FILE *f = fopen(path, "w");
    if (!f) { wm_alert("Couldn't save the dashboard.", "Internal storage isn't writable.", (const char *const[]){ "OK" }, 1, 0, NULL, NULL); return; }
    fprintf(f, "bench-dashboard 1\nname=%s\nlayout=%d\nwindow=%d\nfx=%.3f\nfy=%.3f\n", d->name, d->layout, d->win_idx, d->fx, d->fy);
    for (int i = 0; i < MAXP; i++) {
        fprintf(f, "pane=%d type=%d warn=%g down=%g ch=", i, d->cfg[i].type, d->cfg[i].warn, d->cfg[i].down);
        for (int s = 0; s < d->cfg[i].ns; s++) fprintf(f, "%s%s", s ? "," : "", d->cfg[i].ch[s]);
        fputc('\n', f);
    }
    fclose(f);
    plat_sound("click");
}

static bool dash_load(dash_t *d, const char *name)
{
    char path[160], line[200];
    dash_path(name, path, sizeof path);
    FILE *f = fopen(path, "r");
    if (!f) return false;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "name=", 5)) snprintf(d->name, sizeof d->name, "%s", line + 5);
        else if (!strncmp(line, "layout=", 7)) d->layout = LV_CLAMP(0, atoi(line + 7), LAY_N - 1);
        else if (!strncmp(line, "window=", 7)) d->win_idx = LV_CLAMP(0, atoi(line + 7), 3);
        else if (!strncmp(line, "fx=", 3)) d->fx = atof(line + 3);
        else if (!strncmp(line, "fy=", 3)) d->fy = atof(line + 3);
        else if (!strncmp(line, "pane=", 5)) {
            int i = atoi(line + 5);
            if (i < 0 || i >= MAXP) continue;
            pc_cfg_t *c = &d->cfg[i];
            memset(c, 0, sizeof *c);
            char *t = strstr(line, "type="), *w = strstr(line, "warn="), *dn = strstr(line, "down="), *ch = strstr(line, "ch=");
            if (t) c->type = LV_CLAMP(0, atoi(t + 5), PC_TYPES - 1);
            if (w) c->warn = atof(w + 5);
            if (dn) c->down = atof(dn + 5);
            if (ch) {
                char *tok = strtok(ch + 3, ",");
                while (tok && c->ns < PC_MAX_SERIES) { snprintf(c->ch[c->ns++], 32, "%s", tok); tok = strtok(NULL, ","); }
            }
        }
    }
    fclose(f);
    d->fx = LV_CLAMP(0.25f, d->fx, 0.75f);
    d->fy = LV_CLAMP(0.25f, d->fy, 0.75f);
    return true;
}

/* ---- panes and splitters ------------------------------------------------------------------ */
/* the chosen pane: a whole ring just inside its edge, over its chart */
static void ring_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_current_target_obj(e);
    if (!lv_obj_get_user_data(o)) return;
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.bg_opa = LV_OPA_TRANSP;
    r.border_color = lv_color_hex(C_SEL);
    r.border_width = ui_line();
    lv_draw_rect(lv_event_get_layer(e), &r, &a);
}
static void pane_select(dash_t *d, int i)
{
    d->sel = i;
    for (int k = 0; k < MAXP; k++)
        if (d->pane[k]) {                                     /* the ring is drawn after the pane's contents (ring_draw) */
            lv_obj_set_style_outline_width(d->pane[k], 0, 0);
            lv_obj_set_user_data(d->pane[k], (void *)(intptr_t)(k == i));
            lv_obj_invalidate(d->pane[k]);
        }
}

static void on_pane_press(lv_event_t *e)
{
    dash_t *d = lv_event_get_user_data(e);
    lv_obj_t *t = lv_event_get_current_target_obj(e);
    for (int i = 0; i < MAXP; i++) if (d->pane[i] == t) pane_select(d, i);
}

static void apply_window(dash_t *d)
{
    for (int i = 0; i < MAXP; i++) {
        d->cfg[i].window_s = WINDOWS[d->win_idx];
        if (d->chart[i]) pchart_set_cfg(d->chart[i], &d->cfg[i]);
    }
    if (d->winpop) ui_popup_set(d->winpop, d->win_idx);
}

static void build_panes(dash_t *d)
{
    for (int i = 0; i < MAXP; i++) {
        if (d->pane[i]) lv_obj_delete(d->pane[i]);
        d->pane[i] = d->chart[i] = NULL;
    }
    for (int i = 0; i < LAY_PANES[d->layout]; i++) {
        lv_obj_t *p = lv_obj_create(d->area);
        lv_obj_remove_style_all(p);
        lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_outline_color(p, lv_color_hex(C_SEL), 0);
        lv_obj_set_style_outline_pad(p, ui_hair(), 0);
        lv_obj_add_event_cb(p, ring_draw, LV_EVENT_DRAW_POST, NULL);
        lv_obj_add_event_cb(p, on_pane_press, LV_EVENT_PRESSED, d);
        d->pane[i] = p;
        d->cfg[i].window_s = WINDOWS[d->win_idx];
        d->chart[i] = pchart_create(p, &d->cfg[i]);
        lv_obj_set_size(d->chart[i], LV_PCT(100), LV_PCT(100));
        lv_obj_add_flag(d->chart[i], LV_OBJ_FLAG_EVENT_BUBBLE);
        pchart_link(d->chart[i], d->link);
    }
    pane_select(d, LV_MIN(d->sel, LAY_PANES[d->layout] - 1));
    layout_panes(d);
}

static void place(lv_obj_t *o, int x, int y, int w, int h)
{
    if (!o) return;
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, LV_MAX(1, w), LV_MAX(1, h));
}

static void layout_panes(dash_t *d)
{
    lv_obj_update_layout(d->area);
    int W = lv_obj_get_width(d->area), H = lv_obj_get_height(d->area), g = PT(8);
    int lw = (int)((W - g) * d->fx), th = (int)((H - g) * d->fy);
    bool sv = false, sh = false;
    switch (d->layout) {
    case LAY_ONE: place(d->pane[0], 0, 0, W, H); break;
    case LAY_COLS: place(d->pane[0], 0, 0, lw, H); place(d->pane[1], lw + g, 0, W - lw - g, H); sv = true; break;
    case LAY_ROWS: place(d->pane[0], 0, 0, W, th); place(d->pane[1], 0, th + g, W, H - th - g); sh = true; break;
    case LAY_GRID:
        place(d->pane[0], 0, 0, lw, th); place(d->pane[1], lw + g, 0, W - lw - g, th);
        place(d->pane[2], 0, th + g, lw, H - th - g); place(d->pane[3], lw + g, th + g, W - lw - g, H - th - g);
        sv = sh = true;
        break;
    case LAY_TOP2:
        place(d->pane[0], 0, 0, W, th);
        place(d->pane[1], 0, th + g, lw, H - th - g); place(d->pane[2], lw + g, th + g, W - lw - g, H - th - g);
        sv = sh = true;
        break;
    }
    if (sv) { int y0 = d->layout == LAY_TOP2 ? th + g : 0; place(d->split_v, lw, y0, g, H - y0); lv_obj_remove_flag(d->split_v, LV_OBJ_FLAG_HIDDEN); }
    else lv_obj_add_flag(d->split_v, LV_OBJ_FLAG_HIDDEN);
    if (sh) { place(d->split_h, 0, th, W, g); lv_obj_remove_flag(d->split_h, LV_OBJ_FLAG_HIDDEN); }
    else lv_obj_add_flag(d->split_h, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(d->split_v);
    lv_obj_move_foreground(d->split_h);
}

static void on_split(lv_event_t *e)
{
    dash_t *d = lv_event_get_user_data(e);
    lv_obj_t *s = lv_event_get_current_target_obj(e);
    lv_event_code_t c = lv_event_get_code(e);
    if (c != LV_EVENT_PRESSING) return;
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    lv_area_t a;
    lv_obj_get_coords(d->area, &a);
    if (s == d->split_v) d->fx = LV_CLAMP(0.25f, (float)(p.x - a.x1) / (a.x2 - a.x1), 0.75f);
    else d->fy = LV_CLAMP(0.25f, (float)(p.y - a.y1) / (a.y2 - a.y1), 0.75f);
    layout_panes(d);
}

static void split_draw(lv_event_t *e)
{
    lv_obj_t *s = lv_event_get_target_obj(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(s, &a);
    bool vert = (a.y2 - a.y1) > (a.x2 - a.x1);
    int cx = (a.x1 + a.x2) / 2, cy = (a.y1 + a.y2) / 2, len = PT(18);
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    for (int k = -1; k <= 1; k++) {
        lv_area_t r = vert ? (lv_area_t){ cx + k * PT(2), cy - len / 2, cx + k * PT(2) + ui_hair() - 1, cy + len / 2 }
                           : (lv_area_t){ cx - len / 2, cy + k * PT(2), cx + len / 2, cy + k * PT(2) + ui_hair() - 1 };
        d.bg_color = lv_color_hex(C_SH);
        lv_draw_rect(layer, &d, &r);
    }
}

static lv_obj_t *splitter(dash_t *d)
{
    lv_obj_t *s = lv_obj_create(d->area);
    lv_obj_remove_style_all(s);
    lv_obj_add_flag(s, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_ext_click_area(s, PT(6));
    lv_obj_add_event_cb(s, on_split, LV_EVENT_ALL, d);
    lv_obj_add_event_cb(s, split_draw, LV_EVENT_DRAW_MAIN, NULL);
    return s;
}

/* ---- pane configuration window ------------------------------------------------------------ */
typedef struct { dash_t *d; int pane; wm_win_t *w; lv_obj_t *checks[TSDB_MAX_CH], *type; } cfgwin_t;

static const char *const TYPE_ICONS[PC_TYPES] = { "c_line", "c_bars", "c_hist", "c_gauge", "c_stat" };
static void cfg_cancel(lv_event_t *e) { cfgwin_t *c = lv_event_get_user_data(e); wm_close(c->w); }
static void cfg_done(lv_event_t *e)
{
    cfgwin_t *c = lv_event_get_user_data(e);
    pc_cfg_t *pc = &c->d->cfg[c->pane];
    pc->type = ui_popup_get(c->type);
    pc->ns = 0;
    for (int i = 0; i < tsdb_count() && pc->ns < PC_MAX_SERIES; i++) {
        if (!c->checks[i] || !ui_check_get(c->checks[i])) continue;
        tsdb_info_t in;
        tsdb_info(i, &in);
        snprintf(pc->ch[pc->ns++], 32, "%s", in.id);
    }
    if (c->d->chart[c->pane]) pchart_set_cfg(c->d->chart[c->pane], pc);
    wm_close(c->w);
}
static void cfg_closed(wm_win_t *w) { lv_free(wm_user(w)); }

static void configure_pane(void *arg)
{
    dash_t *d = arg;
    cfgwin_t *c = lv_malloc_zeroed(sizeof *c);
    c->d = d;
    c->pane = d->sel;
    char t[64];
    snprintf(t, sizeof t, "Pane %d \xc2\xb7 %s", d->sel + 1, d->name);
    wm_win_cfg_t wc = { .title = t, .x = -1, .w = 340, .h = 300, .app_name = "Dashboards", .on_close = cfg_closed, .user = c };
    c->w = wm_window(&wc);
    lv_obj_t *b = wm_content(c->w);
    lv_obj_t *col = lv_obj_create(b);
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_remove_flag(col, LV_OBJ_FLAG_SCROLLABLE);
    ui_flex(col, LV_FLEX_FLOW_COLUMN, 8, 10);
    lv_obj_t *g = ui_group(col, "Chart", false);
    wm_item_t types[PC_TYPES];
    memset(types, 0, sizeof types);
    for (int k = 0; k < PC_TYPES; k++) { types[k].label = PC_TYPE_NAMES[k]; types[k].icon = TYPE_ICONS[k]; }
    lv_obj_t *slot = ui_labeled(g, "Type:", 60);
    c->type = ui_popup(slot, types, PC_TYPES, d->cfg[d->sel].type, 150, NULL, NULL);
    g = ui_group(col, "Channels", false);
    for (int i = 0; i < tsdb_count(); i++) {
        tsdb_info_t in;
        tsdb_info(i, &in);
        char lab[96];
        snprintf(lab, sizeof lab, "%s (%s) \xc2\xb7 %s", in.name, in.unit, in.source);
        bool on = false;
        for (int s = 0; s < d->cfg[d->sel].ns; s++) if (!strcmp(d->cfg[d->sel].ch[s], in.id)) on = true;
        c->checks[i] = ui_check(g, lab, on, NULL, NULL);
    }
    if (!tsdb_count()) ui_label(g, "No sensors yet. Plug a STEMMA QT sensor into the backpack.", T5F_BODY, C_INK);
    ui_caption(g, "Up to four. Gauge, Stat, Bars and Histogram show the first.", 0);
    lv_obj_t *br = lv_obj_create(col);
    lv_obj_remove_style_all(br);
    lv_obj_set_size(br, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(br, LV_FLEX_FLOW_ROW, 12, 0);
    lv_obj_set_flex_align(br, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    ui_button(br, "Cancel", false, cfg_cancel, c);
    ui_button(br, "OK", true, cfg_done, c);
    wm_fit_height(c->w);
}

/* ---- menus ---------------------------------------------------------------------------------- */
static void act_new(void *a);
static void act_save(void *a) { dash_save(a); }
static void act_close(void *a) { wm_close(((dash_t *)a)->win); }
static void act_type(dash_t *d, int t) { d->cfg[d->sel].type = t; if (d->chart[d->sel]) pchart_set_cfg(d->chart[d->sel], &d->cfg[d->sel]); }
static void act_line(void *a) { act_type(a, PC_LINE); }
static void act_bars(void *a) { act_type(a, PC_BAR); }
static void act_hist(void *a) { act_type(a, PC_HIST); }
static void act_gauge(void *a) { act_type(a, PC_GAUGE); }
static void act_stat(void *a) { act_type(a, PC_STAT); }
static void set_layout(dash_t *d, int l) { d->layout = l; build_panes(d); }
static void act_l0(void *a) { set_layout(a, 0); }
static void act_l1(void *a) { set_layout(a, 1); }
static void act_l2(void *a) { set_layout(a, 2); }
static void act_l3(void *a) { set_layout(a, 3); }
static void act_l4(void *a) { set_layout(a, 4); }

typedef struct { wm_item_t file[5], pane[7], layout[LAY_N]; wm_menu_t menus[3]; } dmenus_t;
static void menus_build(dmenus_t *m, dash_t *d)
{
    wm_item_t file[] = { { "New dashboard", "Ctrl N", act_new, d, false }, { "Save", "Ctrl S", act_save, d, false },
                         { NULL, NULL, NULL, NULL, false }, { "Close", "Ctrl W", act_close, d, false } };
    wm_item_t pane[] = { { "Configure...", "Ctrl E", configure_pane, d, false }, { NULL, NULL, NULL, NULL, false },
                         { "Line", NULL, act_line, d, false }, { "Bars", NULL, act_bars, d, false },
                         { "Histogram", NULL, act_hist, d, false }, { "Gauge", NULL, act_gauge, d, false },
                         { "Stat", NULL, act_stat, d, false } };
    void (*lays[LAY_N])(void *) = { act_l0, act_l1, act_l2, act_l3, act_l4 };
    memcpy(m->file, file, sizeof file);
    memcpy(m->pane, pane, sizeof pane);
    for (int i = 0; i < LAY_N; i++) m->layout[i] = (wm_item_t){ LAY_NAMES[i], NULL, lays[i], d, false };
    m->menus[0] = (wm_menu_t){ "File", m->file, 4 };
    m->menus[1] = (wm_menu_t){ "Pane", m->pane, 7 };
    m->menus[2] = (wm_menu_t){ "Layout", m->layout, LAY_N };
}

static void on_key(wm_win_t *w, uint32_t key, uint8_t mods)
{
    (void)mods;
    dash_t *d = wm_user(w);
    if (key == 's' || key == 'S') dash_save(d);
    else if (key == 'e' || key == 'E') configure_pane(d);
    else if (key == 'n' || key == 'N') act_new(NULL);
}

static void on_resize(wm_win_t *w, int cw, int ch)
{
    (void)cw; (void)ch;
    dash_t *d = wm_user(w);
    if (d && d->area) layout_panes(d);
}

static void on_close(wm_win_t *w)
{
    dash_t *d = wm_user(w);
    lv_free(lv_obj_get_user_data(d->bar));     /* menus */
    lv_free(d);
}

static void on_win_pop(lv_event_t *e)
{
    dash_t *d = lv_event_get_user_data(e);
    d->win_idx = ui_popup_get(lv_event_get_current_target_obj(e));
    apply_window(d);
}

/* Default first dashboard: whatever channels exist, spread over four panes. */
static void default_cfg(dash_t *d)
{
    d->layout = LAY_GRID;
    d->win_idx = 1;
    d->fx = 0.56f; d->fy = 0.52f;
    static const pc_type_t types[MAXP] = { PC_LINE, PC_GAUGE, PC_STAT, PC_BAR };
    /* the first channels, but never the microphone: a chart showing it keeps the mic open */
    int pick[TSDB_MAX_CH], n = 0;
    for (int i = 0; i < tsdb_count(); i++) {
        tsdb_info_t in;
        if (tsdb_info(i, &in) && strncmp(in.id, "mic.", 4)) pick[n++] = i;
    }
    for (int i = 0; i < MAXP; i++) {
        memset(&d->cfg[i], 0, sizeof d->cfg[i]);
        d->cfg[i].type = types[i];
        if (n) {
            tsdb_info_t in;
            tsdb_info(pick[i % n], &in);
            snprintf(d->cfg[i].ch[0], 32, "%s", in.id);
            d->cfg[i].ns = 1;
        }
    }
}

static wm_win_t *open_dash(const char *name)
{
    dash_t *d = lv_malloc_zeroed(sizeof *d);
    d->link = 1 + (s_count % 7);
    s_count++;
    snprintf(d->name, sizeof d->name, "%s", name ? name : "Bench dashboard");
    default_cfg(d);
    if (name) dash_load(d, name);
    dmenus_t *m = lv_malloc_zeroed(sizeof *m);
    menus_build(m, d);
    wm_win_cfg_t c = { .title = d->name, .x = -1, .w = 420, .h = 300, .resizable = true, .min_w = 240, .min_h = 160,
                       .app_name = "Dashboards", .menus = m->menus, .menu_count = 3, .on_resize = on_resize,
                       .on_close = on_close, .on_key = on_key, .user = d };
    d->win = wm_window(&c);
    lv_obj_t *b = wm_content(d->win);
    ui_flex(b, LV_FLEX_FLOW_COLUMN, 6, 4);
    d->bar = lv_obj_create(b);
    lv_obj_remove_style_all(d->bar);
    lv_obj_set_size(d->bar, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(d->bar, LV_FLEX_FLOW_ROW, 6, 0);
    lv_obj_set_flex_align(d->bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_user_data(d->bar, m);
    ui_label(d->bar, "Show:", T5F_UI, C_INK);
    wm_item_t wins[4];
    memset(wins, 0, sizeof wins);
    for (int k = 0; k < 4; k++) wins[k].label = WIN_NAMES[k];
    d->winpop = ui_popup(d->bar, wins, 4, d->win_idx, 130, on_win_pop, d);
    wm_help(d->winpop, "Time window", "How much history every chart in this dashboard shows.");
    d->area = lv_obj_create(b);
    lv_obj_remove_style_all(d->area);
    lv_obj_set_width(d->area, LV_PCT(100));
    lv_obj_set_flex_grow(d->area, 1);
    lv_obj_remove_flag(d->area, LV_OBJ_FLAG_SCROLLABLE);
    d->split_v = splitter(d);
    d->split_h = splitter(d);
    build_panes(d);
    apply_window(d);
    return d->win;
}

static void act_new(void *a)
{
    (void)a;
    char n[40];
    snprintf(n, sizeof n, "Dashboard %d", s_count + 1);
    wm_win_t *w = open_dash(NULL);
    dash_t *d = wm_user(w);
    snprintf(d->name, sizeof d->name, "%s", n);
    wm_set_title(w, n);
}

static void dash_open(const char *arg)
{
    if (arg && *arg) { open_dash(arg); return; }
    /* first open: the saved bench dashboard if there is one */
    char p[160];
    dash_path("Bench dashboard", p, sizeof p);
    FILE *f = fopen(p, "r");
    if (f) { fclose(f); open_dash("Bench dashboard"); }
    else open_dash(NULL);
}

static const app_t DASH = { "dashboards", "Dashboards", "dashboards", dash_open, true };
void app_dashboards_register(void) { app_register(&DASH); }
