// Graph: plots up to three functions of x, y = ..., on a grid you can zoom and pan (drag).
// Its own small parser: numbers, x, pi, e, + - * / ^, parentheses, and sin cos tan asin acos
// atan sqrt abs ln log exp floor ceil. A typing slip shows as a message, not a crash.
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "t5desk/app.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

/* ---- expressions: compiled once to a little stack program ---------------------------------------- */
enum { OPN_NUM, OPN_X, OPN_ADD, OPN_SUB, OPN_MUL, OPN_DIV, OPN_POW, OPN_NEG, OPN_FN };
typedef struct { unsigned char op, fn; double v; } ins_t;
typedef struct { ins_t ins[96]; int n; bool ok; char err[48]; } prog_t;
typedef struct { const char *s; prog_t *p; } ps_t;
static const char *const FNS[] = { "sin", "cos", "tan", "asin", "acos", "atan", "sqrt", "abs", "ln", "log", "exp", "floor", "ceil" };
#define NFN ((int)(sizeof FNS / sizeof FNS[0]))

static void emit(ps_t *s, unsigned char op, unsigned char fn, double v)
{
    if (s->p->n >= 96) { s->p->ok = false; snprintf(s->p->err, sizeof s->p->err, "too long"); return; }
    s->p->ins[s->p->n++] = (ins_t){ op, fn, v };
}
static void skip(ps_t *s) { while (*s->s == ' ') s->s++; }
static void expr(ps_t *s);
static void primary(ps_t *s)
{
    skip(s);
    const char *c = s->s;
    if (isdigit((unsigned char)*c) || *c == '.') { char *e; double v = strtod(c, &e); s->s = e; emit(s, OPN_NUM, 0, v); }
    else if (*c == '(') { s->s++; expr(s); skip(s); if (*s->s == ')') s->s++; else if (s->p->ok) { s->p->ok = false; snprintf(s->p->err, sizeof s->p->err, "a ( isn't closed"); } }
    else if (isalpha((unsigned char)*c)) {
        char w[8];
        int n = 0;
        while (isalpha((unsigned char)s->s[0]) && n < 7) w[n++] = (char)tolower((unsigned char)*s->s++);
        w[n] = 0;
        if (!strcmp(w, "x")) emit(s, OPN_X, 0, 0);
        else if (!strcmp(w, "pi")) emit(s, OPN_NUM, 0, M_PI);
        else if (!strcmp(w, "e")) emit(s, OPN_NUM, 0, M_E);
        else {
            int f = -1;
            for (int i = 0; i < NFN; i++) if (!strcmp(w, FNS[i])) f = i;
            if (f < 0) { if (s->p->ok) { s->p->ok = false; snprintf(s->p->err, sizeof s->p->err, "\"%s\" isn't known", w); } return; }
            primary(s);                                      /* sin x, or sin(x) */
            emit(s, OPN_FN, (unsigned char)f, 0);
        }
    } else if (s->p->ok) { s->p->ok = false; snprintf(s->p->err, sizeof s->p->err, *c ? "unexpected \"%c\"" : "something's missing", *c); }
}
static void power(ps_t *s)
{
    skip(s);
    if (*s->s == '-') { s->s++; power(s); emit(s, OPN_NEG, 0, 0); return; }
    if (*s->s == '+') { s->s++; power(s); return; }
    primary(s);
    skip(s);
    if (*s->s == '^') { s->s++; power(s); emit(s, OPN_POW, 0, 0); }   /* right to left: 2^3^2 = 2^9 */
}
static void term(ps_t *s)
{
    power(s);
    for (;;) {
        skip(s);
        char c = *s->s;
        if (c == '*' || c == '/') { s->s++; power(s); emit(s, c == '*' ? OPN_MUL : OPN_DIV, 0, 0); }
        else if (c == '(' || isalpha((unsigned char)c) || ((isdigit((unsigned char)c) || c == '.') && s->p->n)) { power(s); emit(s, OPN_MUL, 0, 0); }   /* 2x, 3(x+1), x sin x */
        else return;
    }
}
static void expr(ps_t *s)
{
    term(s);
    for (;;) {
        skip(s);
        char c = *s->s;
        if (c == '+' || c == '-') { s->s++; term(s); emit(s, c == '+' ? OPN_ADD : OPN_SUB, 0, 0); } else return;
    }
}
static void compile(const char *src, prog_t *p)
{
    memset(p, 0, sizeof *p);
    p->ok = true;
    ps_t s = { src, p };
    expr(&s);
    skip(&s);
    if (p->ok && *s.s) { p->ok = false; snprintf(p->err, sizeof p->err, "unexpected \"%c\"", *s.s); }
    if (!p->n) p->ok = false;
}
static double run(const prog_t *p, double x)
{
    double st[48];
    int sp = 0;
    for (int i = 0; i < p->n; i++) {
        const ins_t *in = &p->ins[i];
        switch (in->op) {
        case OPN_NUM: st[sp++] = in->v; break;
        case OPN_X: st[sp++] = x; break;
        case OPN_NEG: st[sp - 1] = -st[sp - 1]; break;
        case OPN_FN: {
            double a = st[sp - 1];
            static double (*const F[])(double) = { sin, cos, tan, asin, acos, atan, sqrt, fabs, log, log10, exp, floor, ceil };
            st[sp - 1] = F[in->fn](a);
            break;
        }
        default: {
            double b = st[--sp], a = st[sp - 1];
            st[sp - 1] = in->op == OPN_ADD ? a + b : in->op == OPN_SUB ? a - b : in->op == OPN_MUL ? a * b : in->op == OPN_DIV ? a / b : pow(a, b);
        }
        }
        if (sp >= 47) return NAN;
    }
    return sp ? st[sp - 1] : NAN;
}

/* ---- the window ------------------------------------------------------------------------------- */
static const uint32_t COL[] = { 0x1f3fd6, 0xc42d16, 0x0b7a5c };
static PSRAM_BSS struct {
    wm_win_t *w;
    lv_obj_t *plot, *fields[3], *msg;
    prog_t prog[3];
    double cx, cy, span;                 /* centre, and the width shown */
} G;

static void recompile(void)
{
    char m[96] = "";
    for (int i = 0; i < 3; i++) {
        const char *t = lv_textarea_get_text(G.fields[i]);
        while (*t == ' ') t++;
        if (!t[0]) { G.prog[i].ok = false; G.prog[i].n = 0; continue; }
        compile(t, &G.prog[i]);
        if (!G.prog[i].ok && !m[0]) snprintf(m, sizeof m, "y%d: %s", i + 1, G.prog[i].err[0] ? G.prog[i].err : "not a formula");
    }
    lv_label_set_text(G.msg, m[0] ? m : "Drag to move around; + and - zoom.");
    lv_obj_set_style_text_color(G.msg, lv_color_hex(m[0] ? 0xc42d16 : C_INK2), 0);
    lv_obj_invalidate(G.plot);
}
static double nice_step(double range)
{
    double raw = range / 8, mag = pow(10, floor(log10(raw))), f = raw / mag;
    return (f < 1.5 ? 1 : f < 3.5 ? 2 : f < 7.5 ? 5 : 10) * mag;
}
static void plot_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int w = a.x2 - a.x1 + 1, h = a.y2 - a.y1 + 1;
    double sx = w / G.span, ys = h / G.span * (double)w / h;       /* the same scale both ways */
    double hspan = h / sx;
    double x0 = G.cx - G.span / 2, y1 = G.cy + hspan / 2;
    lv_draw_rect_dsc_t bg;
    lv_draw_rect_dsc_init(&bg);
    bg.bg_color = lv_color_hex(0xffffff);
    lv_draw_rect(l, &bg, &a);
    (void)ys;
    double step = nice_step(G.span);
    lv_draw_line_dsc_t ln;
    lv_draw_line_dsc_init(&ln);
    lv_draw_label_dsc_t t;
    lv_draw_label_dsc_init(&t);
    t.font = ui_font(T5F_META);
    t.color = lv_color_hex(0x8a8a9a);
    char b[24];
    /* grid lines, then the curves, then the axis numbers on top */
    for (int pass = 0; pass < 2; pass++) {
        if (pass) {
    /* the curves: a segment per two pixels, broken where the value jumps off the chart */
    for (int f = 0; f < 3; f++) {
        if (!G.prog[f].ok) continue;
        ln.color = lv_color_hex(COL[f]);
        ln.width = PT(2);
        ln.round_start = ln.round_end = 1;
        bool have = false;
        double lastpy = 0;
        int lastpx = 0;
        for (int px = 0; px <= w; px += 2) {
            double y = run(&G.prog[f], x0 + px / sx);
            double py = (y1 - y) * sx;
            bool ok = isfinite(y) && py > -h && py < 2 * h;
            if (ok && have && fabs(py - lastpy) < h) {
                ln.p1 = (lv_point_precise_t){ a.x1 + lastpx, a.y1 + (int)lastpy };
                ln.p2 = (lv_point_precise_t){ a.x1 + px, a.y1 + (int)py };
                lv_draw_line(l, &ln);
            }
            have = ok; lastpy = py; lastpx = px;
        }
    }
        }
    for (double gx = ceil(x0 / step) * step; gx <= x0 + G.span; gx += step) {     /* grid, and its labels on the axes */
        int px = a.x1 + (int)lround((gx - x0) * sx);
        ln.color = lv_color_hex(fabs(gx) < step / 2 ? 0x6e695f : 0xe4e4ee);
        ln.width = fabs(gx) < step / 2 ? PT(1) : 1;
        ln.p1 = (lv_point_precise_t){ px, a.y1 }; ln.p2 = (lv_point_precise_t){ px, a.y2 };
        if (!pass) lv_draw_line(l, &ln);
        if (pass && fabs(gx) > step / 2) {
            snprintf(b, sizeof b, "%g", gx);
            t.text = b; t.text_local = 1;
            int ay = LV_CLAMP(a.y1, a.y1 + (int)lround(y1 * sx) + PT(2), a.y2 - PT(14));
            lv_area_t ta = { px + PT(2), ay, px + PT(2) + PT(6) * (int)strlen(b), ay + PT(13) };
            lv_draw_rect(l, &bg, &ta);
            lv_draw_label(l, &t, &ta);
        }
    }
    for (double gy = floor(y1 / step) * step; gy >= y1 - hspan; gy -= step) {
        int py = a.y1 + (int)lround((y1 - gy) * sx);
        ln.color = lv_color_hex(fabs(gy) < step / 2 ? 0x6e695f : 0xe4e4ee);
        ln.width = fabs(gy) < step / 2 ? PT(1) : 1;
        ln.p1 = (lv_point_precise_t){ a.x1, py }; ln.p2 = (lv_point_precise_t){ a.x2, py };
        if (!pass) lv_draw_line(l, &ln);
        if (pass && fabs(gy) > step / 2) {
            snprintf(b, sizeof b, "%g", gy);
            t.text = b; t.text_local = 1;
            int ax = LV_CLAMP(a.x1, a.x1 + (int)lround(-x0 * sx) + PT(3), a.x2 - PT(40));
            lv_area_t ta = { ax, py - PT(14), ax + PT(6) * (int)strlen(b), py - PT(1) };
            lv_draw_rect(l, &bg, &ta);
            lv_draw_label(l, &t, &ta);
        }
    }
    }
}

static void on_change(lv_event_t *e) { (void)e; recompile(); }
static void zoom(double k) { G.span = LV_CLAMP(0.01, G.span * k, 1e6); lv_obj_invalidate(G.plot); }
static void on_in(lv_event_t *e) { (void)e; zoom(0.5); }
static void on_out(lv_event_t *e) { (void)e; zoom(2); }
static void on_home(lv_event_t *e) { (void)e; G.cx = 0; G.cy = 0; G.span = 20; lv_obj_invalidate(G.plot); }
static void on_drag(lv_event_t *e)
{
    (void)e;
    lv_point_t v;
    lv_indev_get_vect(lv_indev_active(), &v);
    double sx = lv_obj_get_width(G.plot) / G.span;
    G.cx -= v.x / sx;
    G.cy += v.y / sx;
    lv_obj_invalidate(G.plot);
}
static void closed(wm_win_t *w) { (void)w; memset(&G, 0, sizeof G); }
static void graph_open(const char *arg)
{
    (void)arg;
    if (G.w) { wm_focus(G.w); return; }
    wm_win_cfg_t c = { .title = "Graph", .x = -1, .w = 600, .h = 380, .resizable = true, .app_name = "Graph", .on_close = closed };
    G.w = wm_window(&c);
    G.span = 20;
    lv_obj_t *root = lv_obj_create(wm_content(G.w));
    lv_obj_remove_style_all(root);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    ui_flex(root, LV_FLEX_FLOW_ROW, 10, 10);
    lv_obj_t *left = lv_obj_create(root);
    lv_obj_remove_style_all(left);
    lv_obj_set_size(left, PT(190), LV_PCT(100));
    ui_flex(left, LV_FLEX_FLOW_COLUMN, 6, 0);
    static const char *const INIT[] = { "sin(x)", "x^2/8 - 2", "" };
    lv_group_t *g = lv_group_get_default();
    for (int i = 0; i < 3; i++) {
        lv_obj_t *r = lv_obj_create(left);
        lv_obj_remove_style_all(r);
        lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
        ui_flex(r, LV_FLEX_FLOW_ROW, 4, 0);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        char b[8];
        snprintf(b, sizeof b, "y%d =", i + 1);
        ui_label(r, b, T5F_UI, COL[i]);
        G.fields[i] = ui_field(r, INIT[i], 140);
        lv_obj_set_flex_grow(G.fields[i], 1);
        lv_obj_add_event_cb(G.fields[i], on_change, LV_EVENT_VALUE_CHANGED, NULL);
        if (g) lv_group_add_obj(g, G.fields[i]);
    }
    G.msg = ui_label(left, "", T5F_META, C_INK2);
    lv_obj_set_width(G.msg, LV_PCT(100));
    lv_label_set_long_mode(G.msg, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *zr = lv_obj_create(left);
    lv_obj_remove_style_all(zr);
    lv_obj_set_size(zr, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(zr, LV_FLEX_FLOW_ROW, 6, 0);
    lv_obj_t *bi = ui_button(zr, "+", false, on_in, NULL);
    lv_obj_set_style_min_width(bi, PT(34), 0);
    lv_obj_t *bo = ui_button(zr, "-", false, on_out, NULL);
    lv_obj_set_style_min_width(bo, PT(34), 0);
    ui_button(zr, "Home", false, on_home, NULL);
    lv_obj_t *hint = ui_label(left, "Try:\n  x^3 - 3x\n  sqrt(abs x)\n  1/x\n  sin(x)/x", T5F_META, C_INK2);
    lv_obj_set_width(hint, LV_PCT(100));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_MODE_WRAP);
    G.plot = lv_obj_create(root);
    lv_obj_remove_style_all(G.plot);
    lv_obj_set_size(G.plot, 1, LV_PCT(100));
    lv_obj_set_flex_grow(G.plot, 1);
    lv_obj_set_style_border_color(G.plot, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(G.plot, ui_hair(), 0);
    lv_obj_add_flag(G.plot, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(G.plot, plot_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(G.plot, on_drag, LV_EVENT_PRESSING, NULL);
    recompile();
}
static const app_t GRAPH = { "graph", "Graph", "graph", graph_open, APP_APPLICATION };
void app_graph_register(void) { app_register(&GRAPH); }
