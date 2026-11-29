#pragma once
/* Window manager: OS 9-style windows on a desktop with a menubar, pull-down menus, alerts,
 * a control strip, desktop icons and touch lock. Everything runs on the UI task. */
#include <stdbool.h>
#include "lvgl.h"

typedef struct wm_win wm_win_t;

typedef struct {
    const char *label;            /* NULL = separator */
    const char *shortcut;         /* shown right-aligned, e.g. "Ctrl W" */
    void (*fn)(void *arg);
    void *arg;
    bool disabled;
} wm_item_t;

typedef struct {
    const char *title;
    const wm_item_t *items;
    int count;
} wm_menu_t;

typedef struct {
    const char *title;
    int x, y, w, h;               /* points; x < 0 = cascade automatically */
    int min_w, min_h;             /* points; 0 = defaults */
    bool resizable;               /* grow box */
    const char *info;             /* item-count strip under the title bar, or NULL */
    const char *app_name;         /* shown on the menubar's right while active */
    const wm_menu_t *menus;       /* this window's menus (after the system menu) */
    int menu_count;
    void (*on_resize)(wm_win_t *w, int content_w_pt, int content_h_pt);
    void (*on_close)(wm_win_t *w);     /* before it's deleted */
    void (*on_key)(wm_win_t *w, uint32_t key, uint8_t mods);   /* shortcuts the window wants */
    void *user;
} wm_win_cfg_t;

void wm_init(void);                         /* builds the desktop on the active screen */
void wm_rebuild(void);                      /* after a UI scale change: recreate chrome, reopen windows */
wm_win_t *wm_window(const wm_win_cfg_t *cfg);
lv_obj_t *wm_content(wm_win_t *w);          /* parent for the window's contents */
void wm_content_size(wm_win_t *w, int *w_pt, int *h_pt);
void *wm_user(wm_win_t *w);
void wm_close(wm_win_t *w);
void wm_focus(wm_win_t *w);
wm_win_t *wm_active(void);
void wm_set_title(wm_win_t *w, const char *title);
void wm_set_info(wm_win_t *w, const char *info);
void wm_toggle_collapse(wm_win_t *w);
void wm_toggle_zoom(wm_win_t *w);
int wm_count(void);

/* System menu (the logo) items, added by apps at startup. */
void wm_add_system_item(const char *label, void (*fn)(void *), void *arg);

/* Alert: modal, centered. buttons[default_idx] gets the default ring and Enter; Esc picks 0. */
typedef void (*wm_alert_cb_t)(int button, void *arg);
void wm_alert(const char *title, const char *message, const char *const *buttons, int count, int default_idx,
              wm_alert_cb_t cb, void *arg);

/* Desktop icons (volumes, Trash, app aliases): double-tap opens. */
void wm_desktop_icon(const char *label, const char *icon, void (*open)(void *), void *arg);

/* Keys that reach the window manager (from the keyboard driver, on the UI task).
 * mods: bit 0 shift, 1 sym, 2 ctrl, 3 alt (t5kbd). Returns true when handled. */
bool wm_key(uint32_t key, uint8_t mods);

void wm_set_touch_lock(bool on);
bool wm_touch_locked(void);
lv_obj_t *wm_icon(lv_obj_t *parent, const char *name, int size_pt);   /* icons.c */
