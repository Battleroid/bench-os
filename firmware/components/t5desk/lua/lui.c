// The ui module for Lua apps: windows with Platinum controls, built on the UI task.
//   local w = ui.window{ title = "Blinker", w = 260, h = 160 }
//   local lab = w:label("Ready")
//   w:button("Blink", function() lab:set("On") end)
//   w:check("Fast", false, function(on) end)
//   w:slider(0, 100, 50, function(v) end)
//   w:popup({ "Red", "Green" }, 1, function(i) end)
//   w:field("text", function(s) end)              -- runs when Enter is pressed
//   w:chart{ type = "line", channels = { "bmp390.temp" }, window = 600, height = 120 }
//   local r = w:row()   local g = w:group("Title") -- containers with the same methods
//   x:set(v)  x:get()  x:enable(false)  w:close()  w:onclose(fn)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lrt_priv.h"
#include "t5desk/pchart.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

#define MT "bench.ui"
enum { K_WIN, K_BOX, K_LABEL, K_BUTTON, K_CHECK, K_SLIDER, K_POPUP, K_FIELD, K_CHART };

typedef struct {
    lapp_t *a;                   /* NULL once the app is gone */
    int h, kind, ref, closeref;
    wm_win_t *win;               /* K_WIN */
    int min, max;
} rec_t;

typedef struct { int h; } ud_t;

/* ---- handle bookkeeping (UI task) ------------------------------------------------------- */
static int new_handle(lapp_t *a)
{
    for (int i = 1; i < LO_MAX; i++) if (!a->obj[i] && !a->objdata[i]) return i;
    return 0;
}
static void on_delete(lv_event_t *e)
{
    rec_t *r = lv_event_get_user_data(e);
    if (r->a) { r->a->obj[r->h] = NULL; r->a->objdata[r->h] = NULL; }
    free(r);
}
static rec_t *track(lapp_t *a, lv_obj_t *o, int kind, int ref)
{
    int h = new_handle(a);
    if (!h || !o) return NULL;
    rec_t *r = calloc(1, sizeof *r);
    r->a = a;
    r->h = h;
    r->kind = kind;
    r->ref = ref;
    r->closeref = LUA_NOREF;
    a->obj[h] = o;
    a->objdata[h] = r;
    lv_obj_add_event_cb(o, on_delete, LV_EVENT_DELETE, r);
    return r;
}
static void post_value(rec_t *r, int argt, double num, const char *str)
{
    if (!r->a || r->ref == LUA_NOREF || r->ref == LUA_REFNIL) return;
    lev_t ev = { .kind = EV_CALL, .ref = r->ref, .argt = argt, .num = num, .str = str ? strdup(str) : NULL };
    lrt_post(r->a, &ev);
}

/* ---- ops run on the UI task -------------------------------------------------------------- */
typedef struct {
    lapp_t *a;
    int parent, kind, ref, result;
    const char *text;
    char *title;
    int w, h, sel, n;
    double v1, v2, v3;
    bool flag;
    const char *items[24];
    pc_cfg_t pc;
    int chart_h;
    char out[256];               /* get() */
    double outnum;
    int outt;
} op_t;

static void win_closed(wm_win_t *w)
{
    rec_t *r = wm_user(w);
    if (!r || !r->a) return;
    lapp_t *a = r->a;
    a->nwin--;
    lev_t ev = { .kind = EV_WINCLOSED, .ref = r->closeref, .handle = r->h };
    lrt_post(a, &ev);
    plat_sem_give(a->sem);
}

static lv_obj_t *container(lapp_t *a, int h)
{
    if (h <= 0 || h >= LO_MAX || !a->obj[h]) return NULL;
    rec_t *r = a->objdata[h];
    if (r->kind == K_WIN) return wm_content(r->win);
    return r->kind == K_BOX ? a->obj[h] : NULL;
}

static void cb_click(lv_event_t *e) { post_value(lv_event_get_user_data(e), 0, 0, NULL); }
static void cb_check(lv_event_t *e) { post_value(lv_event_get_user_data(e), 2, ui_check_get(lv_event_get_current_target_obj(e)), NULL); }
static void cb_slider(lv_event_t *e) { post_value(lv_event_get_user_data(e), 1, ui_slider_get(lv_event_get_current_target_obj(e)), NULL); }
static void cb_popup(lv_event_t *e) { post_value(lv_event_get_user_data(e), 1, ui_popup_get(lv_event_get_current_target_obj(e)) + 1, NULL); }
static void cb_field(lv_event_t *e) { post_value(lv_event_get_user_data(e), 3, 0, lv_textarea_get_text(lv_event_get_current_target_obj(e))); }

static void op_window(void *p)
{
    op_t *o = p;
    wm_win_cfg_t c = { .title = o->title, .x = -1, .w = o->w, .h = o->h, .resizable = o->flag, .app_name = o->a->name, .on_close = win_closed };
    wm_win_t *w = wm_window(&c);
    lv_obj_t *b = wm_content(w);
    ui_flex(b, LV_FLEX_FLOW_COLUMN, 6, 8);
    lv_obj_add_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    rec_t *r = track(o->a, wm_content(w), K_WIN, LUA_NOREF);
    if (!r) { wm_close(w); o->result = 0; return; }
    r->win = w;
    o->a->nwin++;
    o->a->had_win = true;
    o->result = r->h;
    wm_set_user(w, r);
}

static void op_add(void *p)
{
    op_t *o = p;
    lv_obj_t *parent = container(o->a, o->parent);
    o->result = 0;
    if (!parent) return;
    lv_obj_t *obj = NULL;
    rec_t *r = NULL;
    switch (o->kind) {
    case K_LABEL:
        obj = ui_label(parent, o->text, T5F_BODY, C_INK);
        if (lv_obj_get_style_flex_flow(parent, 0) == LV_FLEX_FLOW_COLUMN) {   /* in a row, labels size to their text */
            lv_obj_set_width(obj, LV_PCT(100));
            lv_label_set_long_mode(obj, LV_LABEL_LONG_MODE_WRAP);
        }
        r = track(o->a, obj, K_LABEL, LUA_NOREF);
        break;
    case K_BUTTON:
        obj = ui_button(parent, o->text, o->flag, NULL, NULL);
        r = track(o->a, obj, K_BUTTON, o->ref);
        if (r) lv_obj_add_event_cb(obj, cb_click, LV_EVENT_CLICKED, r);
        break;
    case K_CHECK:
        obj = ui_check(parent, o->text, o->flag, NULL, NULL);
        r = track(o->a, obj, K_CHECK, o->ref);
        if (r) lv_obj_add_event_cb(obj, cb_check, LV_EVENT_VALUE_CHANGED, r);
        break;
    case K_SLIDER: {
        lv_obj_update_layout(parent);
        int wpt = LV_MAX(80, PX2PT(lv_obj_get_content_width(parent)) - 10);
        obj = ui_slider(parent, wpt, (int)o->v1, (int)o->v2, (int)o->v3, 0, true, NULL, NULL);
        r = track(o->a, obj, K_SLIDER, o->ref);
        if (r) { r->min = (int)o->v1; r->max = (int)o->v2; lv_obj_add_event_cb(obj, cb_slider, LV_EVENT_VALUE_CHANGED, r); }
        break;
    }
    case K_POPUP: {
        wm_item_t it[24];
        memset(it, 0, sizeof it);
        for (int i = 0; i < o->n; i++) it[i].label = o->items[i];
        obj = ui_popup(parent, it, o->n, LV_CLAMP(0, o->sel, o->n - 1), 120, NULL, NULL);
        r = track(o->a, obj, K_POPUP, o->ref);
        if (r) lv_obj_add_event_cb(obj, cb_popup, LV_EVENT_VALUE_CHANGED, r);
        break;
    }
    case K_FIELD:
        lv_obj_update_layout(parent);
        obj = ui_field(parent, o->text, LV_MAX(80, PX2PT(lv_obj_get_content_width(parent)) - 4));
        r = track(o->a, obj, K_FIELD, o->ref);
        if (r) lv_obj_add_event_cb(obj, cb_field, LV_EVENT_READY, r);
        { lv_group_t *g = lv_group_get_default(); if (g) lv_group_add_obj(g, obj); }
        break;
    case K_CHART:
        obj = pchart_create(parent, &o->pc);
        lv_obj_set_size(obj, LV_PCT(100), PT(o->chart_h));
        r = track(o->a, obj, K_CHART, LUA_NOREF);
        break;
    case K_BOX:
        obj = lv_obj_create(parent);
        lv_obj_remove_style_all(obj);
        lv_obj_set_size(obj, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
        if (o->text) {                                           /* a group box */
            lv_obj_t *body = ui_group(parent, o->text, false);
            lv_obj_delete(obj);
            obj = body;
        } else {
            ui_flex(obj, o->flag ? LV_FLEX_FLOW_ROW_WRAP : LV_FLEX_FLOW_COLUMN, 6, 0);
            lv_obj_set_flex_align(obj, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        }
        r = track(o->a, obj, K_BOX, LUA_NOREF);
        break;
    }
    if (!r && obj) lv_obj_delete(obj);
    o->result = r ? r->h : 0;
}

static void op_set(void *p)
{
    op_t *o = p;
    lv_obj_t *obj = o->parent > 0 && o->parent < LO_MAX ? o->a->obj[o->parent] : NULL;
    if (!obj) { o->result = 0; return; }
    rec_t *r = o->a->objdata[o->parent];
    o->result = 1;
    switch (r->kind) {
    case K_WIN: if (o->text) wm_set_title(r->win, o->text); break;
    case K_LABEL: lv_label_set_text(obj, o->text ? o->text : ""); break;
    case K_BUTTON: lv_label_set_text(lv_obj_get_child(obj, 0), o->text ? o->text : ""); break;
    case K_CHECK: ui_check_set(obj, o->flag); break;
    case K_SLIDER: ui_slider_set(obj, (int)o->v1); break;
    case K_POPUP: ui_popup_set(obj, (int)o->v1 - 1); break;
    case K_FIELD: lv_textarea_set_text(obj, o->text ? o->text : ""); break;
    default: o->result = 0;
    }
}
static void op_get(void *p)
{
    op_t *o = p;
    lv_obj_t *obj = o->parent > 0 && o->parent < LO_MAX ? o->a->obj[o->parent] : NULL;
    o->outt = 0;
    if (!obj) return;
    rec_t *r = o->a->objdata[o->parent];
    switch (r->kind) {
    case K_LABEL: snprintf(o->out, sizeof o->out, "%s", lv_label_get_text(obj)); o->outt = 3; break;
    case K_FIELD: snprintf(o->out, sizeof o->out, "%s", lv_textarea_get_text(obj)); o->outt = 3; break;
    case K_CHECK: o->outnum = ui_check_get(obj); o->outt = 2; break;
    case K_SLIDER: o->outnum = ui_slider_get(obj); o->outt = 1; break;
    case K_POPUP: o->outnum = ui_popup_get(obj) + 1; o->outt = 1; break;
    default: break;
    }
}
static void op_enable(void *p)
{
    op_t *o = p;
    lv_obj_t *obj = o->parent > 0 && o->parent < LO_MAX ? o->a->obj[o->parent] : NULL;
    if (!obj) return;
    if (o->flag) lv_obj_remove_state(obj, LV_STATE_DISABLED); else lv_obj_add_state(obj, LV_STATE_DISABLED);
    lv_obj_invalidate(obj);
}
static void op_close(void *p)
{
    op_t *o = p;
    if (o->parent <= 0 || o->parent >= LO_MAX || !o->a->obj[o->parent]) return;
    rec_t *r = o->a->objdata[o->parent];
    if (r->kind == K_WIN) wm_close(r->win);
}
static void op_onclose(void *p)
{
    op_t *o = p;
    if (o->parent <= 0 || o->parent >= LO_MAX || !o->a->obj[o->parent]) return;
    rec_t *r = o->a->objdata[o->parent];
    r->closeref = o->ref;
}

void lui_close_all(lapp_t *a)
{
    for (int i = 1; i < LO_MAX; i++) {
        rec_t *r = a->objdata[i];
        if (!r) continue;
        r->a = NULL;                     /* late delete events must not touch the app */
        if (r->kind == K_WIN && r->win) { wm_set_user(r->win, NULL); wm_close(r->win); }
        a->obj[i] = NULL;
        a->objdata[i] = NULL;
    }
    a->nwin = 0;
}

/* ---- Lua side ------------------------------------------------------------------------------ */
static int push_handle(lua_State *L, int h)
{
    if (!h) return luaL_error(L, "the window is closed, or it has too many controls");
    ud_t *u = lua_newuserdatauv(L, sizeof *u, 0);
    u->h = h;
    luaL_setmetatable(L, MT);
    return 1;
}
static int self_h(lua_State *L) { return ((ud_t *)luaL_checkudata(L, 1, MT))->h; }
static int ref_fn(lua_State *L, int idx)
{
    if (lua_isnoneornil(L, idx)) return LUA_NOREF;
    luaL_checktype(L, idx, LUA_TFUNCTION);
    lua_pushvalue(L, idx);
    return luaL_ref(L, LUA_REGISTRYINDEX);
}

static int l_window(lua_State *L)
{
    lapp_t *a = lrt_self(L);
    op_t o = { .a = a, .w = 260, .h = 180 };
    const char *title = a->name;
    if (lua_istable(L, 1)) {
        lua_getfield(L, 1, "title"); if (lua_isstring(L, -1)) title = lua_tostring(L, -1);
        lua_getfield(L, 1, "w"); if (lua_isnumber(L, -1)) o.w = (int)lua_tointeger(L, -1);
        lua_getfield(L, 1, "h"); if (lua_isnumber(L, -1)) o.h = (int)lua_tointeger(L, -1);
        lua_getfield(L, 1, "resizable"); o.flag = lua_toboolean(L, -1);
        lua_pop(L, 4);
    } else if (lua_isstring(L, 1)) title = lua_tostring(L, 1);
    o.title = strdup(title);
    plat_ui_sync(op_window, &o);
    free(o.title);
    return push_handle(L, o.result);
}

static int add(lua_State *L, op_t *o) { plat_ui_sync(op_add, o); return push_handle(L, o->result); }
static int m_label(lua_State *L) { op_t o = { .a = lrt_self(L), .parent = self_h(L), .kind = K_LABEL, .text = luaL_optstring(L, 2, "") }; return add(L, &o); }
static int m_button(lua_State *L)
{
    op_t o = { .a = lrt_self(L), .parent = self_h(L), .kind = K_BUTTON, .text = luaL_checkstring(L, 2), .ref = ref_fn(L, 3), .flag = lua_toboolean(L, 4) };
    return add(L, &o);
}
static int m_check(lua_State *L)
{
    op_t o = { .a = lrt_self(L), .parent = self_h(L), .kind = K_CHECK, .text = luaL_checkstring(L, 2), .flag = lua_toboolean(L, 3), .ref = ref_fn(L, 4) };
    return add(L, &o);
}
static int m_slider(lua_State *L)
{
    op_t o = { .a = lrt_self(L), .parent = self_h(L), .kind = K_SLIDER, .v1 = luaL_checknumber(L, 2), .v2 = luaL_checknumber(L, 3),
               .v3 = luaL_optnumber(L, 4, luaL_checknumber(L, 2)), .ref = ref_fn(L, 5) };
    if (o.v2 <= o.v1) return luaL_error(L, "slider: max must be more than min");
    return add(L, &o);
}
static int m_popup(lua_State *L)
{
    luaL_checktype(L, 2, LUA_TTABLE);
    op_t o = { .a = lrt_self(L), .parent = self_h(L), .kind = K_POPUP, .sel = (int)luaL_optinteger(L, 3, 1) - 1, .ref = ref_fn(L, 4) };
    o.n = (int)lua_rawlen(L, 2);
    if (o.n < 1) return luaL_error(L, "popup: needs at least one item");
    if (o.n > 24) o.n = 24;
    for (int i = 0; i < o.n; i++) { lua_rawgeti(L, 2, i + 1); o.items[i] = luaL_checkstring(L, -1); }
    int r = add(L, &o);
    return r;                                  /* item strings stay on the stack until return */
}
static int m_field(lua_State *L) { op_t o = { .a = lrt_self(L), .parent = self_h(L), .kind = K_FIELD, .text = luaL_optstring(L, 2, ""), .ref = ref_fn(L, 3) }; return add(L, &o); }
static int m_row(lua_State *L) { op_t o = { .a = lrt_self(L), .parent = self_h(L), .kind = K_BOX, .flag = true }; return add(L, &o); }
static int m_col(lua_State *L) { op_t o = { .a = lrt_self(L), .parent = self_h(L), .kind = K_BOX }; return add(L, &o); }
static int m_group(lua_State *L) { op_t o = { .a = lrt_self(L), .parent = self_h(L), .kind = K_BOX, .text = luaL_checkstring(L, 2) }; return add(L, &o); }
static int m_chart(lua_State *L)
{
    luaL_checktype(L, 2, LUA_TTABLE);
    op_t o = { .a = lrt_self(L), .parent = self_h(L), .kind = K_CHART, .chart_h = 120 };
    o.pc.type = PC_LINE;
    o.pc.window_s = 600;
    lua_getfield(L, 2, "type");
    const char *t = lua_tostring(L, -1);
    if (t) {
        static const char *const N[] = { "line", "bars", "hist", "gauge", "stat" };
        for (int k = 0; k < 5; k++) if (!strcmp(t, N[k])) o.pc.type = k;
    }
    lua_getfield(L, 2, "window");
    if (lua_isnumber(L, -1)) o.pc.window_s = (int)lua_tointeger(L, -1);
    lua_getfield(L, 2, "height");
    if (lua_isnumber(L, -1)) o.chart_h = (int)lua_tointeger(L, -1);
    lua_getfield(L, 2, "channels");
    if (lua_istable(L, -1)) {
        int n = (int)lua_rawlen(L, -1);
        for (int i = 0; i < n && o.pc.ns < PC_MAX_SERIES; i++) {
            lua_rawgeti(L, -1, i + 1);
            if (lua_isstring(L, -1)) snprintf(o.pc.ch[o.pc.ns++], sizeof o.pc.ch[0], "%s", lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 4);
    return add(L, &o);
}
static int m_set(lua_State *L)
{
    op_t o = { .a = lrt_self(L), .parent = self_h(L) };
    if (lua_isboolean(L, 2)) o.flag = lua_toboolean(L, 2);
    else if (lua_isnumber(L, 2)) { o.v1 = lua_tonumber(L, 2); o.text = lua_tostring(L, 2); }
    else o.text = luaL_tolstring(L, 2, NULL);
    plat_ui_sync(op_set, &o);
    return 0;
}
static int m_get(lua_State *L)
{
    op_t o = { .a = lrt_self(L), .parent = self_h(L) };
    plat_ui_sync(op_get, &o);
    if (o.outt == 3) lua_pushstring(L, o.out);
    else if (o.outt == 2) lua_pushboolean(L, o.outnum != 0);
    else if (o.outt == 1) lua_pushinteger(L, (lua_Integer)o.outnum);
    else lua_pushnil(L);
    return 1;
}
static int m_enable(lua_State *L) { op_t o = { .a = lrt_self(L), .parent = self_h(L), .flag = lua_isnone(L, 2) || lua_toboolean(L, 2) }; plat_ui_sync(op_enable, &o); return 0; }
static int m_close(lua_State *L) { op_t o = { .a = lrt_self(L), .parent = self_h(L) }; plat_ui_sync(op_close, &o); return 0; }
static int m_onclose(lua_State *L) { op_t o = { .a = lrt_self(L), .parent = self_h(L), .ref = ref_fn(L, 2) }; plat_ui_sync(op_onclose, &o); return 0; }

/* ui.alert(title, message): a note alert; doesn't wait for OK */
typedef struct { char t[96], m[200]; } alert_t;
static void alert_ui(void *p)
{
    alert_t *al = p;
    static const char *const ok[] = { "OK" };
    wm_alert_kind(WM_NOTE, al->t, al->m, ok, 1, 0, NULL, NULL);
}
static int l_alert(lua_State *L)
{
    alert_t al;
    snprintf(al.t, sizeof al.t, "%s", luaL_checkstring(L, 1));
    snprintf(al.m, sizeof al.m, "%s", luaL_optstring(L, 2, ""));
    plat_ui_sync(alert_ui, &al);
    return 0;
}

void lui_open(lua_State *L)
{
    static const luaL_Reg methods[] = {
        { "label", m_label }, { "button", m_button }, { "check", m_check }, { "slider", m_slider }, { "popup", m_popup },
        { "field", m_field }, { "chart", m_chart }, { "row", m_row }, { "column", m_col }, { "group", m_group },
        { "set", m_set }, { "get", m_get }, { "enable", m_enable }, { "close", m_close }, { "onclose", m_onclose }, { NULL, NULL },
    };
    luaL_newmetatable(L, MT);
    luaL_newlib(L, methods);
    lua_setfield(L, -2, "__index");
    lua_pop(L, 1);
    static const luaL_Reg funcs[] = { { "window", l_window }, { "alert", l_alert }, { NULL, NULL } };
    luaL_newlib(L, funcs);
    lua_setglobal(L, "ui");
}
