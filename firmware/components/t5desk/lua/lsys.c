// System modules for Lua apps.
//   sensors.list()                    -> { {id=, name=, unit=, source=, live=}, ... }
//   sensors.read(id)                  -> value, seconds since it was measured (nil if none)
//   sensors.history(id, seconds [,n]) -> { v1, v2, ... } averages, oldest first
//   sensors.channel(id, name, unit [,decimals]); sensors.push(id, value)   -- your own channels
//   gpio.mode(pin, "out"|"in"|"pullup"|"pulldown"); gpio.write(pin, 0|1|bool); gpio.read(pin); gpio.pins()
//   i2c.scan() -> {addr,...}; i2c.read(addr, reg, n) -> string; i2c.write(addr, byte, ...) -> bool
//   fs.read(path); fs.write(path, s); fs.append(path, s); fs.list(dir); fs.exists(path); fs.mkdir(path)
// Paths are relative to the app's folder; others need the "files" permission.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "lrt_priv.h"
#include "t5desk/tsdb.h"

/* ---- sensors ------------------------------------------------------------------------------ */
static int s_list(lua_State *L)
{
    lrt_need(L, LP_SENSORS, "the sensors");
    lua_newtable(L);
    for (int i = 0; i < tsdb_count(); i++) {
        tsdb_info_t in;
        if (!tsdb_info(i, &in)) continue;
        lua_newtable(L);
        lua_pushstring(L, in.id); lua_setfield(L, -2, "id");
        lua_pushstring(L, in.name); lua_setfield(L, -2, "name");
        lua_pushstring(L, in.unit); lua_setfield(L, -2, "unit");
        lua_pushstring(L, in.source); lua_setfield(L, -2, "source");
        lua_pushboolean(L, in.live); lua_setfield(L, -2, "live");
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}
static int ch_of(lua_State *L, int idx)
{
    const char *id = luaL_checkstring(L, idx);
    int c = tsdb_find(id);
    if (c < 0) luaL_error(L, "no sensor channel called \"%s\" (sensors.list() shows them)", id);
    return c;
}
static int s_read(lua_State *L)
{
    lrt_need(L, LP_SENSORS, "the sensors");
    float v;
    uint32_t t;
    if (!tsdb_last(ch_of(L, 1), &v, &t)) { lua_pushnil(L); return 1; }
    lua_pushnumber(L, v);
    lua_pushnumber(L, (plat_ms() - t) / 1000.0);
    return 2;
}
static int s_history(lua_State *L)
{
    lrt_need(L, LP_SENSORS, "the sensors");
    int c = ch_of(L, 1);
    double secs = luaL_checknumber(L, 2);
    int n = (int)luaL_optinteger(L, 3, 120);
    if (n < 1) n = 1;
    if (n > 600) n = 600;
    uint32_t now = plat_ms(), span = (uint32_t)(secs * 1000);
    tsdb_pt_t *pts = malloc(sizeof *pts * n);
    if (!pts) return luaL_error(L, "not enough memory");
    int k = tsdb_query(c, now > span ? now - span : 0, now, n, pts);
    lua_createtable(L, k, 0);
    for (int i = 0; i < k; i++) { lua_pushnumber(L, pts[i].avg); lua_rawseti(L, -2, i + 1); }
    free(pts);
    return 1;
}
static int s_channel(lua_State *L)
{
    lrt_need(L, LP_SENSORS, "the sensors");
    char src[24];
    snprintf(src, sizeof src, "%.23s", lrt_self(L)->name);
    int c = tsdb_channel(luaL_checkstring(L, 1), luaL_checkstring(L, 2), luaL_optstring(L, 3, ""), src, (int)luaL_optinteger(L, 4, 2));
    if (c < 0) return luaL_error(L, "too many sensor channels");
    lua_pushstring(L, luaL_checkstring(L, 1));
    return 1;
}
static int s_push(lua_State *L)
{
    lrt_need(L, LP_SENSORS, "the sensors");
    int c = ch_of(L, 1);
    tsdb_push(c, plat_ms(), (float)luaL_checknumber(L, 2));
    tsdb_set_live(c, true);
    return 0;
}

/* ---- GPIO ---------------------------------------------------------------------------------- */
static int pin_of(lua_State *L, int idx)
{
    int pin;
    if (lua_type(L, idx) == LUA_TSTRING) {
        const char *s = lua_tostring(L, idx);
        pin = atoi(s + (s[0] == 'G' || s[0] == 'g'));
    } else pin = (int)luaL_checkinteger(L, idx);
    if (!plat_gpio_allowed(pin)) luaL_error(L, "pin %d can't be used by apps; the free pins are %s", pin, plat_gpio_pins());
    return pin;
}
static int g_mode(lua_State *L)
{
    lrt_need(L, LP_GPIO, "the GPIO pins");
    int pin = pin_of(L, 1);
    static const char *const modes[] = { "in", "out", "pullup", "pulldown", NULL };
    int m = luaL_checkoption(L, 2, "in", modes);
    if (!plat_gpio_mode(pin, m)) return luaL_error(L, "pin %d couldn't be set up", pin);
    return 0;
}
static int g_write(lua_State *L)
{
    lrt_need(L, LP_GPIO, "the GPIO pins");
    int pin = pin_of(L, 1);
    bool v = lua_isboolean(L, 2) ? lua_toboolean(L, 2) : luaL_checkinteger(L, 2) != 0;
    plat_gpio_write(pin, v);
    return 0;
}
static int g_read(lua_State *L)
{
    lrt_need(L, LP_GPIO, "the GPIO pins");
    lua_pushinteger(L, plat_gpio_read(pin_of(L, 1)));
    return 1;
}
static int g_pins(lua_State *L) { lua_pushstring(L, plat_gpio_pins()); return 1; }

/* ---- I2C ---------------------------------------------------------------------------------- */
static int i_scan(lua_State *L)
{
    lrt_need(L, LP_I2C, "the I2C bus");
    uint8_t found[32];
    int n = plat_i2c_scan(found, 32);
    lrt_slice_reset(lrt_self(L));
    lua_createtable(L, n, 0);
    for (int i = 0; i < n; i++) { lua_pushinteger(L, found[i]); lua_rawseti(L, -2, i + 1); }
    return 1;
}
static int i_read(lua_State *L)
{
    lrt_need(L, LP_I2C, "the I2C bus");
    int addr = (int)luaL_checkinteger(L, 1), reg = (int)luaL_optinteger(L, 2, -1), n = (int)luaL_optinteger(L, 3, 1);
    if (n < 1 || n > 256) return luaL_error(L, "i2c.read: 1 to 256 bytes");
    uint8_t buf[256], r = (uint8_t)reg;
    if (!plat_i2c_read((uint8_t)addr, reg >= 0 ? &r : NULL, reg >= 0 ? 1 : 0, buf, (size_t)n)) { lua_pushnil(L); return 1; }
    lua_pushlstring(L, (const char *)buf, (size_t)n);
    return 1;
}
static int i_write(lua_State *L)
{
    lrt_need(L, LP_I2C, "the I2C bus");
    int addr = (int)luaL_checkinteger(L, 1), n = lua_gettop(L) - 1;
    uint8_t buf[64];
    if (n > 64) n = 64;
    for (int i = 0; i < n; i++) buf[i] = (uint8_t)luaL_checkinteger(L, i + 2);
    lua_pushboolean(L, plat_i2c_write((uint8_t)addr, buf, (size_t)n));
    return 1;
}

/* ---- files ---------------------------------------------------------------------------------- */
static const char *resolve(lua_State *L, int idx, char *real, size_t n)
{
    lapp_t *a = lrt_self(L);
    const char *p = luaL_checkstring(L, idx);
    char dev[220];
    if (strstr(p, "..")) luaL_error(L, "paths can't contain \"..\"");
    if (p[0] == '/') {
        size_t dl = strlen(a->dir);
        bool inside = !strncmp(p, a->dir, dl) && (p[dl] == '/' || p[dl] == 0);   /* not /apps/hello-other */
        if (!(a->cfg.perms & LP_FILES) && !inside)
            luaL_error(L, "this app can only use files in its own folder (add \"files\" to its permissions)");
        snprintf(dev, sizeof dev, "%s", p);
    } else snprintf(dev, sizeof dev, "%s/%s", a->dir, p);
    plat_path(dev, real, n);
    return real;
}
static int f_read(lua_State *L)
{
    char real[240];
    FILE *f = fopen(resolve(L, 1, real, sizeof real), "rb");
    if (!f) { lua_pushnil(L); return 1; }
    luaL_Buffer b;
    luaL_buffinit(L, &b);
    char chunk[512];
    size_t n, total = 0;
    while ((n = fread(chunk, 1, sizeof chunk, f)) > 0 && total < 1024 * 1024) { luaL_addlstring(&b, chunk, n); total += n; }
    fclose(f);
    luaL_pushresult(&b);
    return 1;
}
static int f_write_mode(lua_State *L, const char *mode)
{
    char real[240];
    size_t len;
    const char *s = luaL_checklstring(L, 2, &len);
    resolve(L, 1, real, sizeof real);
    char dir[240];
    snprintf(dir, sizeof dir, "%s", real);
    char *sl = strrchr(dir, '/');
    if (sl) { *sl = 0; plat_mkdir(dir); }
    FILE *f = fopen(real, mode);
    bool ok = f && fwrite(s, 1, len, f) == len;
    if (f) fclose(f);
    lua_pushboolean(L, ok);
    return 1;
}
static int f_write(lua_State *L) { return f_write_mode(L, "wb"); }
static int f_append(lua_State *L) { return f_write_mode(L, "ab"); }
static int f_exists(lua_State *L) { char real[240]; struct stat st; lua_pushboolean(L, stat(resolve(L, 1, real, sizeof real), &st) == 0); return 1; }
static int f_mkdir(lua_State *L) { char real[240]; plat_mkdir(resolve(L, 1, real, sizeof real)); return 0; }
static int f_list(lua_State *L)
{
    char real[240];
    if (lua_isnone(L, 1)) lua_pushstring(L, ".");
    const char *path = resolve(L, 1, real, sizeof real);
    if (!strcmp(lua_tostring(L, 1), ".")) { size_t l = strlen(real); if (l > 2 && !strcmp(real + l - 2, "/.")) real[l - 2] = 0; }
    DIR *d = opendir(path);
    lua_newtable(L);
    int i = 0;
    struct dirent *de;
    while (d && (de = readdir(d))) {
        if (de->d_name[0] == '.') continue;
        lua_pushstring(L, de->d_name);
        lua_rawseti(L, -2, ++i);
    }
    if (d) closedir(d);
    return 1;
}

/* ---- serial ports ----------------------------------------------------------------------------
 *   local p = uart.open("mbus" | "rs485", 115200)
 *   p:write("text")  p:read([n [, timeout_ms]]) -> string or nil  p:readline([timeout_ms])  p:close()
 * Ports are closed when the app ends. */
#define UMT "bench.uart"
typedef struct { int port; bool open; } uart_ud_t;
static uart_ud_t *uart_self(lua_State *L)
{
    uart_ud_t *u = luaL_checkudata(L, 1, UMT);
    if (!u->open) luaL_error(L, "the serial port is closed");
    return u;
}
static int u_open(lua_State *L)
{
    lrt_need(L, LP_UART, "the serial ports");
    static const char *const names[] = { "mbus", "rs485", NULL };
    int port = luaL_checkoption(L, 1, "mbus", names);
    int baud = (int)luaL_optinteger(L, 2, 115200);
    lapp_t *a = lrt_self(L);
    if (!plat_uart_open(port, baud)) return luaL_error(L, "the %s port is in use, or %d baud isn't possible", names[port], baud);
    a->uarts |= 1u << port;
    uart_ud_t *u = lua_newuserdatauv(L, sizeof *u, 0);
    u->port = port;
    u->open = true;
    luaL_setmetatable(L, UMT);
    return 1;
}
static int u_write(lua_State *L)
{
    uart_ud_t *u = uart_self(L);
    size_t n;
    const char *s = luaL_checklstring(L, 2, &n);
    lua_pushinteger(L, plat_uart_write(u->port, s, n));
    return 1;
}
static int u_read(lua_State *L)
{
    uart_ud_t *u = uart_self(L);
    int n = (int)luaL_optinteger(L, 2, 256), t = (int)luaL_optinteger(L, 3, 100);
    if (n < 1) n = 1;
    if (n > 1024) n = 1024;
    if (t > 2000) t = 2000;                       /* stays inside the time budget; loop for longer waits */
    char buf[1024];
    int got = plat_uart_read(u->port, buf, (size_t)n, t);
    lrt_slice_reset(lrt_self(L));
    if (got <= 0) { lua_pushnil(L); return 1; }
    lua_pushlstring(L, buf, (size_t)got);
    return 1;
}
static int u_readline(lua_State *L)
{
    uart_ud_t *u = uart_self(L);
    int t = (int)luaL_optinteger(L, 2, 1000);
    if (t > 2000) t = 2000;
    luaL_Buffer b;
    luaL_buffinit(L, &b);
    uint32_t end = plat_ms() + (uint32_t)t;
    bool any = false;
    for (int i = 0; i < 512; i++) {
        char c;
        int left = (int)(end - plat_ms());
        if (left <= 0 || plat_uart_read(u->port, &c, 1, left) != 1) break;
        any = true;
        if (c == '\n') break;
        if (c != '\r') luaL_addchar(&b, c);
    }
    lrt_slice_reset(lrt_self(L));
    luaL_pushresult(&b);
    if (!any) { lua_pop(L, 1); lua_pushnil(L); }
    return 1;
}
static int u_close(lua_State *L)
{
    uart_ud_t *u = luaL_checkudata(L, 1, UMT);
    if (u->open) { plat_uart_close(u->port); lrt_self(L)->uarts &= ~(1u << u->port); u->open = false; }
    return 0;
}
void lsys_close_all(lapp_t *a)
{
    for (int p = 0; p < 2; p++) if (a->uarts & (1u << p)) plat_uart_close(p);
    a->uarts = 0;
}

void lsys_open(lua_State *L)
{
    static const luaL_Reg umethods[] = { { "write", u_write }, { "read", u_read }, { "readline", u_readline }, { "close", u_close }, { NULL, NULL } };
    luaL_newmetatable(L, UMT);
    luaL_newlib(L, umethods);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, u_close);
    lua_setfield(L, -2, "__gc");
    lua_pop(L, 1);
    static const luaL_Reg uart[] = { { "open", u_open }, { NULL, NULL } };
    luaL_newlib(L, uart);
    lua_setglobal(L, "uart");
    static const luaL_Reg sensors[] = { { "list", s_list }, { "read", s_read }, { "history", s_history }, { "channel", s_channel }, { "push", s_push }, { NULL, NULL } };
    static const luaL_Reg gpio[] = { { "mode", g_mode }, { "write", g_write }, { "read", g_read }, { "pins", g_pins }, { NULL, NULL } };
    static const luaL_Reg i2c[] = { { "scan", i_scan }, { "read", i_read }, { "write", i_write }, { NULL, NULL } };
    static const luaL_Reg fs[] = { { "read", f_read }, { "write", f_write }, { "append", f_append }, { "list", f_list }, { "exists", f_exists }, { "mkdir", f_mkdir }, { NULL, NULL } };
    luaL_newlib(L, sensors); lua_setglobal(L, "sensors");
    luaL_newlib(L, gpio); lua_setglobal(L, "gpio");
    luaL_newlib(L, i2c); lua_setglobal(L, "i2c");
    luaL_newlib(L, fs); lua_setglobal(L, "fs");
}
