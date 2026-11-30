// Lua runtime core: app lifecycle, the event queue and timers, the memory cap, the time budget,
// print, packages and their permissions. See lrt.h.
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "lrt_priv.h"
#include "t5desk/wm.h"
#include "t5desk/tsdb.h"
#include "t5desk/app.h"

static lapp_t *s_apps;              /* UI task */

lapp_t *lrt_self(lua_State *L) { return *(lapp_t **)lua_getextraspace(L); }

/* ---- memory cap -------------------------------------------------------------------------- */
static void *l_alloc(void *ud, void *ptr, size_t osize, size_t nsize)
{
    lapp_t *a = ud;
    size_t old = ptr ? osize : 0;
    if (nsize == 0) { plat_realloc(ptr, 0); a->mem -= old; return NULL; }
    if (a->mem - old + nsize > a->mem_cap) return NULL;          /* Lua raises "not enough memory" */
    void *p = plat_realloc(ptr, nsize);
    if (p) a->mem = a->mem - old + nsize;
    return p;
}

/* ---- time budget and stopping ----------------------------------------------------------- */
static void hook(lua_State *L, lua_Debug *ar)
{
    (void)ar;
    lapp_t *a = lrt_self(L);
    if (a->stop) {
        lua_sethook(L, hook, LUA_MASKCOUNT, 1);        /* a pcall in the script can't swallow this */
        luaL_error(L, "stopped");
    }
    /* signed: slice_ms is "now | 1", up to 1 ms in the future, and unsigned it would wrap */
    if (a->slice_ms && (int32_t)(plat_ms() - a->slice_ms) > BUDGET_MS) {
        a->slice_ms = plat_ms();
        if (!a->cfg.keep_going) {
            snprintf(a->err, sizeof a->err, "It ran for more than %d seconds without pausing. Use sleep() or a timer for long work.", BUDGET_MS / 1000);
            a->stop = true;
        }
        luaL_error(L, "ran for more than %d seconds without pausing", BUDGET_MS / 1000);
    }
}
void lrt_slice_reset(lapp_t *a) { if (a->slice_ms) a->slice_ms = plat_ms() | 1; }

/* ---- print -------------------------------------------------------------------------------- */
typedef struct { lapp_t *a; char *text; } print_t;
static void print_ui(void *p)
{
    print_t *pr = p;
    if (!pr->a->detached && pr->a->cfg.print) pr->a->cfg.print(pr->a->cfg.ctx, pr->text);
    free(pr->text);
    free(pr);
}
void lrt_print(lapp_t *a, const char *text)
{
    printf("[%s] %s\n", a->name, text);
    if (!a->cfg.print || a->detached) return;
    print_t *pr = malloc(sizeof *pr);
    if (!pr) return;
    pr->a = a;
    pr->text = strdup(text);
    plat_ui_async(print_ui, pr);
}
static int l_print(lua_State *L)
{
    int n = lua_gettop(L);           /* before buffinit, which pushes a placeholder */
    luaL_Buffer b;
    luaL_buffinit(L, &b);
    for (int i = 1; i <= n; i++) {
        size_t len;
        const char *s = luaL_tolstring(L, i, &len);
        if (i > 1) luaL_addstring(&b, "   ");      /* the fonts have no tab glyph */
        luaL_addvalue(&b);
        (void)s;
    }
    luaL_pushresult(&b);
    lrt_print(lrt_self(L), lua_tostring(L, -1));
    return 0;
}
static int l_sleep(lua_State *L)
{
    lapp_t *a = lrt_self(L);
    int ms = (int)luaL_checkinteger(L, 1);
    for (int left = ms; left > 0 && !a->stop; left -= 50) plat_sleep_ms(left < 50 ? left : 50);
    lrt_slice_reset(a);
    if (a->stop) luaL_error(L, "stopped");
    return 0;
}

void lrt_need(lua_State *L, uint32_t perm, const char *what)
{
    lapp_t *a = lrt_self(L);
    if (a->cfg.perms & perm) return;
    luaL_error(L, "this app didn't ask to use %s (add it to permissions in manifest.toml)", what);
}

/* ---- events ----------------------------------------------------------------------------- */
bool lrt_post(lapp_t *a, const lev_t *ev)
{
    plat_lock();
    int next = (a->qt + 1) % LQ_MAX;
    bool ok = next != a->qh && !a->stop;
    if (ok) { a->q[a->qt] = *ev; a->qt = next; }
    plat_unlock();
    if (ok) plat_sem_give(a->sem);
    else if (ev->str) free(ev->str);
    return ok;
}
static bool pop(lapp_t *a, lev_t *ev)
{
    plat_lock();
    bool ok = a->qh != a->qt;
    if (ok) { *ev = a->q[a->qh]; a->qh = (a->qh + 1) % LQ_MAX; }
    plat_unlock();
    return ok;
}

/* ---- running Lua code --------------------------------------------------------------------- */
static int msgh(lua_State *L)
{
    const char *m = lua_tostring(L, 1);
    if (!m) m = "(an error without a message)";
    luaL_traceback(L, L, m, 1);
    return 1;
}
/* calls the function below nargs arguments on the stack, inside a time slice */
static bool run(lapp_t *a, int nargs, int nres)
{
    lua_State *L = a->L;
    int base = lua_gettop(L) - nargs;
    lua_pushcfunction(L, msgh);
    lua_insert(L, base);
    a->slice_ms = plat_ms() | 1;
    int r = lua_pcall(L, nargs, nres, base);
    a->slice_ms = 0;
    lua_remove(L, base);
    if (r == LUA_OK) return true;
    const char *m = lua_tostring(L, -1);
    if (!a->stop || !a->err[0]) {
        if (!(a->stop && m && strstr(m, "stopped")))       /* a requested stop isn't an error */
            snprintf(a->err, sizeof a->err, "%s", m ? m : "error");
    }
    if (a->cfg.keep_going && !a->stop) { lrt_print(a, a->err); a->err[0] = 0; }
    else a->stop = true;
    lua_pop(L, 1);
    return false;
}

/* ---- timers ----------------------------------------------------------------------------- */
static int timer_add(lua_State *L, bool repeat)
{
    lapp_t *a = lrt_self(L);
    int ms = (int)luaL_checkinteger(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (ms < 10) ms = 10;
    for (int i = 0; i < LT_MAX; i++)
        if (!a->tm[i].live) {
            lua_pushvalue(L, 2);
            a->tm[i] = (ltimer_t){ luaL_ref(L, LUA_REGISTRYINDEX), ++a->next_timer, plat_ms() + ms, repeat ? (uint32_t)ms : 0, true };
            lua_pushinteger(L, a->tm[i].id);
            return 1;
        }
    return luaL_error(L, "too many timers (%d at most)", LT_MAX);
}
static int l_every(lua_State *L) { return timer_add(L, true); }
static int l_after(lua_State *L) { return timer_add(L, false); }
static int l_cancel(lua_State *L)
{
    lapp_t *a = lrt_self(L);
    int id = (int)luaL_checkinteger(L, 1);
    for (int i = 0; i < LT_MAX; i++)
        if (a->tm[i].live && a->tm[i].id == id) { luaL_unref(L, LUA_REGISTRYINDEX, a->tm[i].ref); a->tm[i].live = false; }
    return 0;
}
static bool any_timer(lapp_t *a) { for (int i = 0; i < LT_MAX; i++) if (a->tm[i].live) return true; return false; }
static int next_wait(lapp_t *a)
{
    int best = -1;
    uint32_t now = plat_ms();
    for (int i = 0; i < LT_MAX; i++) {
        if (!a->tm[i].live) continue;
        int d = (int)(a->tm[i].due - now);
        if (d < 0) d = 0;
        if (best < 0 || d < best) best = d;
    }
    return best;
}
static void run_timers(lapp_t *a)
{
    uint32_t now = plat_ms();
    for (int i = 0; i < LT_MAX && !a->stop; i++) {
        ltimer_t *t = &a->tm[i];
        if (!t->live || (int32_t)(now - t->due) < 0) continue;
        int ref = t->ref;
        if (t->period) t->due = now + t->period;
        else t->live = false;
        lua_rawgeti(a->L, LUA_REGISTRYINDEX, ref);
        run(a, 0, 0);
        if (!t->period) luaL_unref(a->L, LUA_REGISTRYINDEX, ref);
    }
}

/* ---- app module ------------------------------------------------------------------------- */
static int l_quit(lua_State *L) { lrt_self(L)->stop = true; return luaL_error(L, "stopped"); }
static int l_memory(lua_State *L) { lapp_t *a = lrt_self(L); lua_pushinteger(L, (lua_Integer)a->mem); lua_pushinteger(L, (lua_Integer)a->mem_cap); return 2; }
static int l_ms(lua_State *L) { lua_pushinteger(L, plat_ms()); return 1; }

/* load(chunk [, chunkname [, mode [, env]]]) with mode forced to "t" */
static int l_load_text(lua_State *L)
{
    size_t len;
    const char *s = luaL_checklstring(L, 1, &len);
    const char *name = luaL_optstring(L, 2, "=(load)");
    int env = !lua_isnone(L, 4) ? 4 : 0;
    int r = luaL_loadbufferx(L, s, len, name, "t");
    if (r == LUA_OK) {
        if (env) { lua_pushvalue(L, env); if (!lua_setupvalue(L, -2, 1)) lua_pop(L, 1); }
        return 1;
    }
    lua_pushnil(L);
    lua_insert(L, -2);
    return 2;
}

static void open_libs(lapp_t *a)
{
    lua_State *L = a->L;
    static const luaL_Reg libs[] = {
        { LUA_GNAME, luaopen_base }, { LUA_TABLIBNAME, luaopen_table }, { LUA_STRLIBNAME, luaopen_string },
        { LUA_MATHLIBNAME, luaopen_math }, { LUA_UTF8LIBNAME, luaopen_utf8 }, { LUA_COLIBNAME, luaopen_coroutine },
        { LUA_OSLIBNAME, luaopen_os }, { NULL, NULL },
    };
    for (const luaL_Reg *l = libs; l->func; l++) { luaL_requiref(L, l->name, l->func, 1); lua_pop(L, 1); }
    /* no file or process access through the base and os libraries: fs is the sandboxed way */
    static const char *const base_off[] = { "dofile", "loadfile", NULL };
    for (int i = 0; base_off[i]; i++) { lua_pushnil(L); lua_setglobal(L, base_off[i]); }
    lua_register(L, "load", l_load_text);       /* text only: crafted bytecode can crash the VM */
    lua_getglobal(L, "os");
    static const char *const os_off[] = { "execute", "exit", "getenv", "remove", "rename", "tmpname", "setlocale", NULL };
    for (int i = 0; os_off[i]; i++) { lua_pushnil(L); lua_setfield(L, -2, os_off[i]); }
    lua_pop(L, 1);
    lua_register(L, "print", l_print);
    lua_register(L, "sleep", l_sleep);
    static const luaL_Reg timer[] = { { "every", l_every }, { "after", l_after }, { "cancel", l_cancel }, { "sleep", l_sleep }, { NULL, NULL } };
    luaL_newlib(L, timer);
    lua_setglobal(L, "timer");
    static const luaL_Reg app[] = { { "quit", l_quit }, { "memory", l_memory }, { "ms", l_ms }, { NULL, NULL } };
    luaL_newlib(L, app);
    lua_pushstring(L, a->name);
    lua_setfield(L, -2, "name");
    lua_pushstring(L, a->dir);
    lua_setfield(L, -2, "dir");
    lua_setglobal(L, "app");
    lui_open(L);
    lsys_open(L);
}

/* ---- the app's thread ------------------------------------------------------------------- */
static char *read_file(const char *dev, size_t *len)
{
    char real[220];
    plat_path(dev, real, sizeof real);
    FILE *f = fopen(real, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || n > 256 * 1024) { fclose(f); return NULL; }
    char *b = malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    if (b) b[n] = 0;
    fclose(f);
    if (len) *len = (size_t)n;
    return b;
}

static void eval(lapp_t *a, const char *code)
{
    lua_State *L = a->L;
    char buf[64];
    snprintf(buf, sizeof buf, "=%s", a->cfg.console ? "console" : a->chunk);
    /* an expression prints its value, as in the stand-alone interpreter */
    lua_pushfstring(L, "return %s;", code);
    int r = luaL_loadbuffer(L, lua_tostring(L, -1), lua_rawlen(L, -1), buf);
    lua_remove(L, -2);
    if (r != LUA_OK) { lua_pop(L, 1); r = luaL_loadbuffer(L, code, strlen(code), buf); }
    if (r != LUA_OK) { lrt_print(a, lua_tostring(L, -1)); lua_pop(L, 1); return; }
    int top = lua_gettop(L) - 1;
    if (!run(a, 0, LUA_MULTRET)) return;
    int n = lua_gettop(L) - top;
    if (n > 0) {
        lua_getglobal(L, "print");
        lua_insert(L, top + 1);
        lua_pcall(L, n, 0, 0);
    }
}

static void close_ui(void *p) { lui_close_all(p); }
static void ended_ui(void *p)
{
    lapp_t *a = p;
    if (!a->detached && a->cfg.ended) a->cfg.ended(a->cfg.ctx, a->err[0] ? a->err : NULL);
    if (a->err[0] && !a->detached && !a->cfg.print) {
        char t[96];
        snprintf(t, sizeof t, "\"%s\" stopped because of a problem.", a->name);
        char m[200];
        const char *nl = strchr(a->err, '\n');
        snprintf(m, sizeof m, "%.*s", nl ? (int)(nl - a->err) : (int)strlen(a->err), a->err);
        static const char *const ok[] = { "OK" };
        wm_alert_kind(WM_STOP, t, m, ok, 1, 0, NULL, NULL);
    }
    for (lapp_t **pp = &s_apps; *pp; pp = &(*pp)->next) if (*pp == a) { *pp = a->next; break; }
    plat_sem_free(a->sem);
    free(a->source);
    free(a);
}

static void app_thread(void *p)
{
    lapp_t *a = p;
    a->L = lua_newstate(l_alloc, a);
    if (!a->L) { snprintf(a->err, sizeof a->err, "There isn't enough memory to start it."); plat_ui_async(ended_ui, a); return; }
    *(lapp_t **)lua_getextraspace(a->L) = a;
    lua_sethook(a->L, hook, LUA_MASKCOUNT, 10000);
    open_libs(a);
    size_t len = 0;
    char *code = a->source;
    if (!code) {
        char path[200];
        snprintf(path, sizeof path, "%s/main.lua", a->dir);
        code = read_file(path, &len);
        if (!code) snprintf(a->err, sizeof a->err, "%s/main.lua couldn't be read.", a->dir);
    } else len = strlen(code);
    if (code) {
        char chunk[70];
        snprintf(chunk, sizeof chunk, "@%s", a->chunk);
        if (luaL_loadbuffer(a->L, code, len, chunk) != LUA_OK) {
            snprintf(a->err, sizeof a->err, "%s", lua_tostring(a->L, -1));
            lua_pop(a->L, 1);
        } else run(a, 0, 0);
        if (code != a->source) free(code);
    }
    while (!a->stop && !a->err[0]) {
        if (!a->cfg.console && a->nwin <= 0 && (a->had_win || !any_timer(a))) {
            /* its windows are closed (or nothing can call it any more): done once the queued
             * events, such as onclose handlers, have run */
            plat_lock();
            bool empty = a->qh == a->qt;
            plat_unlock();
            if (empty) break;
        }
        plat_sem_take(a->sem, next_wait(a));
        lev_t ev;
        while (!a->stop && pop(a, &ev)) {
            if (ev.kind == EV_EVAL) eval(a, ev.str);
            else if (ev.kind == EV_CALL || ev.kind == EV_WINCLOSED) {
                if (ev.ref != LUA_NOREF && ev.ref != LUA_REFNIL) {
                    lua_rawgeti(a->L, LUA_REGISTRYINDEX, ev.ref);
                    int n = 0;
                    if (ev.argt == 1) { lua_pushnumber(a->L, ev.num); n = 1; }
                    else if (ev.argt == 2) { lua_pushboolean(a->L, ev.num != 0); n = 1; }
                    else if (ev.argt == 3) { lua_pushstring(a->L, ev.str ? ev.str : ""); n = 1; }
                    run(a, n, 0);
                }
            }
            free(ev.str);
            if (!a->cfg.keep_going && a->err[0]) break;
        }
        run_timers(a);
    }
    a->stop = true;
    /* its sensor channels: gone until it runs again (charts and the logger say so) */
    for (int c = 0; c < tsdb_count(); c++) {
        tsdb_info_t in;
        if (tsdb_info(c, &in) && !strncmp(in.source, a->name, sizeof in.source - 1)) tsdb_set_live(c, false);
    }
    lsys_close_all(a);
    plat_ui_sync(close_ui, a);
    lev_t ev;
    while (pop(a, &ev)) free(ev.str);
    lua_close(a->L);
    a->L = NULL;
    plat_ui_async(ended_ui, a);
}

lapp_t *lrt_start(const lrt_cfg_t *cfg)
{
    lapp_t *a = calloc(1, sizeof *a);
    if (!a) return NULL;
    a->cfg = *cfg;
    snprintf(a->name, sizeof a->name, "%s", cfg->name ? cfg->name : "Script");
    snprintf(a->dir, sizeof a->dir, "%s", cfg->dir ? cfg->dir : "/data");
    snprintf(a->chunk, sizeof a->chunk, "%s", cfg->chunkname ? cfg->chunkname : "main.lua");
    a->cfg.name = a->name;
    a->cfg.dir = a->dir;
    snprintf(a->icon, sizeof a->icon, "%s", cfg->icon ? cfg->icon : "lua");
    a->cfg.icon = a->icon;
    a->source = cfg->source ? strdup(cfg->source) : NULL;
    a->cfg.source = NULL;
    a->mem_cap = (size_t)(cfg->mem_kb ? cfg->mem_kb : 1024) * 1024;
    a->sem = plat_sem_new();
    if (!a->sem || !plat_thread(app_thread, a, 16, "lua")) { plat_sem_free(a->sem); free(a->source); free(a); return NULL; }
    a->next = s_apps;
    s_apps = a;
    return a;
}

void lrt_stop(lapp_t *a)
{
    for (lapp_t *o = s_apps; o; o = o->next)
        if (o == a) { a->stop = true; plat_sem_give(a->sem); }
}
void lrt_detach(lapp_t *a) { for (lapp_t *o = s_apps; o; o = o->next) if (o == a) { a->detached = true; a->stop = true; plat_sem_give(a->sem); } }
bool lrt_eval(lapp_t *a, const char *code)
{
    lev_t ev = { .kind = EV_EVAL, .str = strdup(code), .ref = LUA_NOREF };
    return ev.str && lrt_post(a, &ev);
}
int lrt_count(void) { int n = 0; for (lapp_t *a = s_apps; a; a = a->next) if (!a->stop) n++; return n; }
const char *lrt_name_at(int i) { for (lapp_t *a = s_apps; a; a = a->next) if (!a->stop && !i--) return a->name; return NULL; }
void lrt_stop_named(const char *name) { for (lapp_t *a = s_apps; a; a = a->next) if (!strcmp(a->name, name)) lrt_stop(a); }
bool lrt_usage(int i, const char **name, const char **icon, size_t *mem, size_t *cap)
{
    for (lapp_t *a = s_apps; a; a = a->next) if (!a->stop && !i--) {
        *name = a->name; *icon = a->icon; *mem = a->mem; *cap = a->mem_cap;
        return true;
    }
    return false;
}
const char *lrt_icon_named(const char *name) { for (lapp_t *a = s_apps; a; a = a->next) if (!a->stop && !strcmp(a->name, name)) return a->icon; return NULL; }

bool lrt_check(const char *code, const char *chunkname, char *err, size_t n)
{
    lua_State *L = luaL_newstate();
    if (!L) { snprintf(err, n, "not enough memory"); return false; }
    char chunk[70];
    snprintf(chunk, sizeof chunk, "@%s", chunkname ? chunkname : "script");
    bool ok = luaL_loadbuffer(L, code, strlen(code), chunk) == LUA_OK;
    if (!ok) snprintf(err, n, "%s", lua_tostring(L, -1));
    lua_close(L);
    return ok;
}

/* ---- packages ----------------------------------------------------------------------------- */
static char *trim(char *s) { while (isspace((unsigned char)*s)) s++; char *e = s + strlen(s); while (e > s && isspace((unsigned char)e[-1])) *--e = 0; return s; }
static void unquote(char *s) { size_t n = strlen(s); if (n >= 2 && (s[0] == '"' || s[0] == '\'')) { memmove(s, s + 1, n - 2); s[n - 2] = 0; } }
bool lrt_read_manifest(const char *dir, lpkg_t *p)
{
    memset(p, 0, sizeof *p);
    snprintf(p->dir, sizeof p->dir, "%s", dir);
    const char *base = strrchr(dir, '/');
    snprintf(p->name, sizeof p->name, "%s", base ? base + 1 : dir);
    snprintf(p->icon, sizeof p->icon, "lua");
    char path[200];
    snprintf(path, sizeof path, "%s/manifest.toml", dir);
    char *t = read_file(path, NULL);
    if (!t) return false;
    for (char *line = strtok(t, "\n"); line; line = strtok(NULL, "\n")) {
        char *hash = strchr(line, '#');
        if (hash) *hash = 0;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char *k = trim(line), *v = trim(eq + 1);
        if (!strcmp(k, "permissions")) {
            if (strstr(v, "sensors")) p->perms |= LP_SENSORS;
            if (strstr(v, "gpio")) p->perms |= LP_GPIO;
            if (strstr(v, "i2c")) p->perms |= LP_I2C;
            if (strstr(v, "files")) p->perms |= LP_FILES;
            if (strstr(v, "uart")) p->perms |= LP_UART;
            continue;
        }
        unquote(v);
        if (!strcmp(k, "name")) snprintf(p->name, sizeof p->name, "%s", v);
        else if (!strcmp(k, "version")) snprintf(p->version, sizeof p->version, "%s", v);
        else if (!strcmp(k, "icon")) snprintf(p->icon, sizeof p->icon, "%s", v);
        else if (!strcmp(k, "memory_kb")) p->mem_kb = atoi(v);
        else if (!strcmp(k, "autostart")) p->autostart = !strcmp(v, "true");
        else if (!strcmp(k, "sdk")) p->sdk = atoi(v);
        else if (!strcmp(k, "main") && strlen(v) > 4 && !strcmp(v + strlen(v) - 4, ".elf") && !strchr(v, '/'))
            snprintf(p->elf, sizeof p->elf, "%s", v);     /* a native app (apps/native.c) */
    }
    free(t);
    /* a PNG icon: named in the manifest, or icon.png in the folder */
    char png[200], real[220];
    struct stat st;
    size_t il = strlen(p->icon);
    if (il > 4 && !strcmp(p->icon + il - 4, ".png") && !strchr(p->icon, '/')) snprintf(png, sizeof png, "%s/%s", dir, p->icon);
    else snprintf(png, sizeof png, "%s/icon.png", dir);
    plat_path(png, real, sizeof real);
    if (stat(real, &st) == 0) snprintf(p->icon, sizeof p->icon, "%s", png);
    else if (il > 4 && !strcmp(p->icon + il - 4, ".png")) snprintf(p->icon, sizeof p->icon, "lua");
    if (p->elf[0] && !strcmp(p->icon, "lua")) snprintf(p->icon, sizeof p->icon, "app");
    return true;
}
int lrt_packages(lpkg_t *out, int max)
{
    static const char *const roots[] = { "/data/apps", "/sd/apps" };
    int n = 0;
    for (int r = 0; r < 2 && n < max; r++) {
        char real[200];
        plat_path(roots[r], real, sizeof real);
        DIR *d = opendir(real);
        struct dirent *de;
        while (d && (de = readdir(d)) && n < max) {
            if (de->d_name[0] == '.') continue;
            char dir[160];
            snprintf(dir, sizeof dir, "%s/%s", roots[r], de->d_name);
            if (lrt_read_manifest(dir, &out[n])) n++;
        }
        if (d) closedir(d);
    }
    return n;
}
const char *lrt_perm_text(uint32_t perms, char *buf, size_t n)
{
    const char *w[5];
    int k = 0;
    if (perms & LP_SENSORS) w[k++] = "the sensors";
    if (perms & LP_GPIO) w[k++] = "the GPIO pins";
    if (perms & LP_I2C) w[k++] = "the I2C bus";
    if (perms & LP_UART) w[k++] = "the serial ports";
    if (perms & LP_FILES) w[k++] = "files outside its own folder";
    buf[0] = 0;
    for (int i = 0; i < k; i++) {
        size_t l = strlen(buf);
        snprintf(buf + l, n - l, "%s%s", i == 0 ? "" : i == k - 1 ? " and " : ", ", w[i]);
    }
    return buf;
}

/* permissions remembered per folder, under a short settings key */
static void perm_key(const char *dir, char *key)
{
    uint32_t h = 2166136261u;
    for (const char *c = dir; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    sprintf(key, "lp%08lx", (unsigned long)h);
}
typedef struct { lpkg_t p; } launch_t;
static launch_t s_pending;
static void start_pkg(const lpkg_t *p)
{
    for (lapp_t *a = s_apps; a; a = a->next)
        if (!a->stop && !strcmp(a->dir, p->dir)) { lrt_print(a, "already running"); return; }
    lrt_cfg_t c = { .name = p->name, .dir = p->dir, .icon = p->icon, .perms = p->perms, .mem_kb = p->mem_kb };
    if (!lrt_start(&c)) {
        static const char *const ok[] = { "OK" };
        wm_alert_kind(WM_STOP, "The app couldn't start.", "There isn't enough memory.", ok, 1, 0, NULL, NULL);
    }
}
/* Apps with autostart = true (sensor drivers, say) start at boot, so their channels log without the
 * app being opened. Only once its permissions were granted: nothing gets access without asking. */
void lrt_autostart(void)
{
    static lpkg_t pk[16];
    int n = lrt_packages(pk, 16);
    for (int i = 0; i < n; i++) {
        if (!pk[i].autostart || pk[i].elf[0]) continue;   /* (native apps don't start themselves) */
        char key[16];
        perm_key(pk[i].dir, key);
        uint32_t granted = (uint32_t)plat_setting_get(key, 0);
        if (!pk[i].perms || ((granted & 0x100) && (granted & pk[i].perms) == pk[i].perms)) start_pkg(&pk[i]);
    }
}
static void perm_answer(int b, void *arg)
{
    (void)arg;
    if (b != 1) return;
    char key[16];
    perm_key(s_pending.p.dir, key);
    plat_setting_set(key, (int)(s_pending.p.perms | 0x100));
    start_pkg(&s_pending.p);
}
void lrt_launch(const char *dir)
{
    lpkg_t p;
    if (!lrt_read_manifest(dir, &p)) {
        static const char *const ok[] = { "OK" };
        wm_alert_kind(WM_STOP, "That isn't a Lua app.", "A Lua app is a folder with manifest.toml and main.lua.", ok, 1, 0, NULL, NULL);
        return;
    }
    if (p.elf[0]) { native_open(dir, NULL); return; }          /* a native app, not Lua */
    char key[16];
    perm_key(dir, key);
    uint32_t granted = (uint32_t)plat_setting_get(key, 0);
    if (!p.perms || ((granted & 0x100) && (granted & p.perms) == p.perms)) { start_pkg(&p); return; }
    s_pending.p = p;
    char what[120], t[120];
    lrt_perm_text(p.perms, what, sizeof what);
    snprintf(t, sizeof t, "\"%s\" wants to use %s.", p.name, what);
    static const char *const btn[] = { "Don't Allow", "Allow" };
    wm_alert_kind(WM_CAUTION, t, "Only allow apps you trust. Bench OS remembers your answer for this app.", btn, 2, 1, perm_answer, NULL);
}
