#pragma once
/* Lua runtime: Lua 5.4 apps, each with its own lua_State and thread, a memory cap, and a time
 * budget per callback. Scripts reach LVGL only through the ui module, whose calls run on the
 * UI task. Modules: ui, sensors, gpio, i2c, uart, fs, timer, app, plus print and sleep.
 *
 * Packages are folders with manifest.toml and main.lua, in /data/apps or /sd/apps:
 *   name = "Blinker"
 *   version = "1.0"
 *   icon = "icon.png"                 # a PNG in the folder, or a built-in icon name such as "lua"
 *   permissions = ["gpio", "sensors"] # sensors, gpio, i2c, uart, files
 *   memory_kb = 512
 * The first launch asks for the permissions; the answer is remembered. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { LP_SENSORS = 1, LP_GPIO = 2, LP_I2C = 4, LP_FILES = 8, LP_UART = 16, LP_ALL = 31 };

typedef struct lapp lapp_t;
typedef struct {
    const char *name;            /* shown in menus and alerts */
    const char *dir;             /* the package folder (fs sandbox root), or NULL */
    const char *source;          /* code to run; NULL = dir/main.lua */
    const char *chunkname;       /* for error messages, e.g. "main.lua" */
    const char *icon;            /* its icon in menus: a wm_icon name or a PNG path; NULL = "lua" */
    uint32_t perms;
    int mem_kb;                  /* 0 = 1024 */
    bool console;                /* keeps running with no windows or timers (Lua Console) */
    bool keep_going;             /* print errors and carry on instead of stopping */
    /* both called on the UI task */
    void (*print)(void *ctx, const char *text);
    void (*ended)(void *ctx, const char *error);   /* error NULL when it ended normally */
    void *ctx;
} lrt_cfg_t;

lapp_t *lrt_start(const lrt_cfg_t *cfg);      /* UI task; NULL when it couldn't start */
void lrt_stop(lapp_t *a);                     /* asks it to stop; ended() follows */
void lrt_detach(lapp_t *a);                   /* the owner goes away: no more callbacks */
bool lrt_eval(lapp_t *a, const char *code);   /* console: run code in the app (expression results printed) */
int lrt_count(void);
const char *lrt_name_at(int i);
void lrt_stop_named(const char *name);
const char *lrt_icon_named(const char *name);
bool lrt_usage(int i, const char **name, const char **icon, size_t *mem, size_t *cap);   /* i-th running app (UI task) */

typedef struct { char name[48], dir[160], icon[200], version[16], elf[48]; uint32_t perms; int mem_kb, sdk; bool autostart; } lpkg_t;   /* icon: name or device path; elf: a native app's file (main = "x.elf") */
int lrt_packages(lpkg_t *out, int max);       /* /data/apps then /sd/apps */
bool lrt_read_manifest(const char *dir, lpkg_t *out);
void lrt_launch(const char *dir);             /* asks for permissions the first time, then starts */
bool lrt_check(const char *code, const char *chunkname, char *err, size_t n);   /* syntax only */
const char *lrt_perm_text(uint32_t perms, char *buf, size_t n);                  /* "GPIO pins and sensors" */
void lrt_autostart(void);                     /* starts the apps with autostart = true (once granted) */
void lrt_install_samples(void);               /* puts the sample apps in /data/apps once */
