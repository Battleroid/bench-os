#pragma once
#define BENCH_VERSION "0.8.0"
/* Built-in apps and the desktop entry point. Lua apps (M5) register through the same table. */
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    const char *id;          /* "panels" */
    const char *name;        /* "Control Panels" */
    const char *icon;        /* wm_icon name */
    void (*open)(const char *arg);
    unsigned char place;     /* APP_HIDDEN, APP_APPLICATION (the Applications submenu and window), APP_ACCESSORY (the system menu itself) */
    size_t (*mem)(void);     /* optional: memory it holds outside its windows (buffers, a game's heap), for About */
    const char *dir;         /* a native app from the card (apps/native.c): its folder, and open is unused */
} app_t;
enum { APP_HIDDEN = 0, APP_APPLICATION = 1, APP_ACCESSORY = 2 };

void app_register(const app_t *app);
bool app_open(const char *id, const char *arg);
int app_count(void);
const app_t *app_at(int i);
/* Opens a file in the app for its kind (pictures in Picture Viewer, text in Notes...). False: none does. */
bool app_open_document(const char *path);

/* Registers the built-in apps, builds the desktop and opens the start-up windows. UI task. */
void desk_start(void);
void desk_sleep(void);       /* the display off until a tap or a key */
void desk_wake(void);
bool desk_asleep(void);
void desk_ask_restart(void); /* alerts that ask first */
void desk_ask_off(void);
/* Re-run after a scale change: rebuilds the desktop and reopens Control Panels. */
void desk_restart(void);

/* Wallpapers: 0 classic blue, 1 periwinkle weave, 2 graphite, 3 bench green. */
void wm_set_wallpaper(int idx);
int wm_wallpaper(void);

/* built-in apps */
void app_about_register(void);
void app_panels_register(void);
void app_notes_register(void);
void app_dashboards_register(void);
void app_files_register(void);
void app_recorder_register(void);
void app_camera_register(void);
void app_mesh_register(void);
void app_media_register(void);
void app_suite_register(void);   /* the desk accessories and small apps (apps/suite.c) */
void app_luatools_register(void);
void native_scan(void);          /* native apps on the card become apps (apps/native.c) */
void native_open(const char *dir, const char *arg);
const struct wm_menu *lua_apps_menu(void);   /* the installed Lua apps, for the system menu */

/* Control Panels submenu (apps/basic.c), shown under the system menu. */
#include "t5desk/wm.h"
extern const wm_menu_t PANELS_MENU;
