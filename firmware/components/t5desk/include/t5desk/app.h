#pragma once
/* Built-in apps and the desktop entry point. Lua apps (M5) register through the same table. */
#include <stdbool.h>

typedef struct {
    const char *id;          /* "panels" */
    const char *name;        /* "Control Panels" */
    const char *icon;        /* wm_icon name */
    void (*open)(const char *arg);
    bool in_system_menu;     /* listed under the logo menu */
} app_t;

void app_register(const app_t *app);
bool app_open(const char *id, const char *arg);
int app_count(void);
const app_t *app_at(int i);

/* Registers the built-in apps, builds the desktop and opens the start-up windows. UI task. */
void desk_start(void);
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
void app_luatools_register(void);
const struct wm_menu *lua_apps_menu(void);   /* the installed Lua apps, for the system menu */

/* Control Panels submenu (apps/basic.c), shown under the system menu. */
#include "t5desk/wm.h"
extern const wm_menu_t PANELS_MENU;
