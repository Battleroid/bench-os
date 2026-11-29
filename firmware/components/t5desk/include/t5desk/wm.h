#pragma once
/* Window manager: OS 9-style windows on a desktop with a menubar, pull-down menus, alerts,
 * a control strip, desktop icons and touch lock. Everything runs on the UI task. */
#include <stdbool.h>
#include <stddef.h>
#include "lvgl.h"

typedef struct wm_win wm_win_t;

struct wm_menu;
typedef struct wm_item {
    const char *label;            /* NULL = separator; end with "..." when it opens a window */
    const char *shortcut;         /* shown right-aligned, e.g. "Ctrl W" */
    void (*fn)(void *arg);
    void *arg;
    bool disabled;
    const char *icon;             /* wm_icon name drawn at 16 pt, or NULL */
    bool checked;                 /* check mark: current state or choice */
    const struct wm_menu *sub;    /* submenu (one level is plenty) */
    uint32_t swatch;              /* colour chip: WM_SWATCH(0xRRGGBB), 0 = none */
} wm_item_t;
#define WM_SWATCH(rgb) (0x01000000u | (rgb))

typedef struct wm_menu {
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
    void (*on_focus)(wm_win_t *w);     /* it came to the front (take the keyboard here) */
    uint32_t tb_color;                 /* 0: the Platinum title bar; else a flat bar and frame in this colour,
                                        * with no stripes or zoom box (sticky notes) */
} wm_win_cfg_t;

void wm_init(void);                         /* builds the desktop on the active screen */
void wm_rebuild(void);                      /* after a UI scale change: recreate chrome, reopen windows */
wm_win_t *wm_window(const wm_win_cfg_t *cfg);
void wm_set_tb_color(wm_win_t *w, uint32_t rgb);     /* a tb_color window: change its colour */
lv_obj_t *wm_content(wm_win_t *w);          /* parent for the window's contents */
void wm_content_size(wm_win_t *w, int *w_pt, int *h_pt);
void *wm_user(wm_win_t *w);
void wm_set_user(wm_win_t *w, void *user);
void wm_close(wm_win_t *w);
void wm_focus(wm_win_t *w);
wm_win_t *wm_active(void);
void wm_set_title(wm_win_t *w, const char *title);
void wm_set_info(wm_win_t *w, const char *info);
void wm_fit_height(wm_win_t *w);            /* shrink or grow to fit the content's children */
void wm_toggle_collapse(wm_win_t *w);
void wm_toggle_zoom(wm_win_t *w);
int wm_count(void);
/* A picture on the desktop instead of the pattern: mode 0 tile, 1 fill (cover, cropped), 2 stretch.
 * NULL or "" takes it away. False, with a sentence in err, if the picture can't be used. */
bool wm_set_desktop_picture(const char *path, int mode, char *err, size_t n);
bool wm_desktop_picture(char *path, size_t n, int *mode);     /* the current one; false: none */
/* Full screen, for games and the like: a black screen-sized object over everything (put the app's
 * picture in it), the desktop hidden, and the sensors and recorder paused (plat_exclusive) until
 * wm_fullscreen_end. */
lv_obj_t *wm_fullscreen_begin(void);
void wm_fullscreen_end(void);
bool wm_fullscreen(void);
bool wm_showing(wm_win_t *w);               /* its contents are on screen: not collapsed, hidden or a closed pop-up */
/* Memory each app's open windows hold (its objects, styles, texts and image buffers), one entry per
 * app name, in window order. Returns the count. */
typedef struct { const char *app; size_t bytes; int windows; } wm_app_mem_t;
int wm_app_memory(wm_app_mem_t *out, int max);
void wm_list(void (*each)(const char *app, const char *title, bool active, void *arg), void *arg);   /* open windows, back to front */

/* System menu (the logo): wm_set_system_menu replaces it (items copied; icons and submenus
 * such as Control Panels welcome); wm_add_system_item appends a plain item. */
void wm_set_system_menu(const wm_item_t *items, int n);
void wm_add_system_item(const char *label, void (*fn)(void *), void *arg);

/* Alert: modal, centered, with an icon, a bold summary and a smaller explanation.
 * buttons[default_idx] gets the default ring and Enter; Esc picks 0 (put Cancel there).
 * wm_alert picks caution when there's a choice and note when there's only OK. */
typedef void (*wm_alert_cb_t)(int button, void *arg);
enum { WM_NOTE, WM_CAUTION, WM_STOP };
void wm_alert(const char *title, const char *message, const char *const *buttons, int count, int default_idx,
              wm_alert_cb_t cb, void *arg);
void wm_alert_kind(int kind, const char *title, const char *message, const char *const *buttons, int count,
                   int default_idx, wm_alert_cb_t cb, void *arg);

/* Menus anywhere. All copy the items (labels too), so they may be temporaries.
 * Pop-up: opens over anchor with item `sel` under the finger; pick(idx) gets -1 on cancel.
 * Forward the anchor's PRESSING / RELEASED / PRESS_LOST events to wm_menu_event() so
 * press-slide-release works. Contextual: at a screen point (pixels), sticky. */
void wm_popup_menu(lv_obj_t *anchor, const wm_item_t *items, int n, int sel, void (*pick)(int idx, void *arg), void *arg);
void wm_context_menu(const wm_item_t *items, int n, int x_px, int y_px);
void wm_menu_event(lv_event_t *e);
bool wm_menu_open(void);
void wm_menu_close(void);

/* Balloon help: the text shown for obj (or its children) while Help > Show Balloons is on.
 * Strings must stay valid while obj exists. */
void wm_help(lv_obj_t *obj, const char *title, const char *text);
bool wm_balloons(void);

/* Desktop icons (volumes, Trash, app aliases): double-tap opens. */
void wm_desktop_icon(const char *label, const char *icon, void (*open)(void *), void *arg);
/* Show or hide a desktop icon by its label (removable volumes come and go). */
void wm_desktop_icon_show(const char *label, bool show);
/* ...with a contextual menu on long-press: context(arg, x_px, y_px) calls wm_context_menu. */
/* App icons on the desktop: added from the Applications window (in the first free cell), removed by
 * their menu or by dropping them on the Trash. */
bool wm_desktop_has_app(const char *app_id);
bool wm_desktop_add_app(const char *app_id);
void wm_desktop_remove_app(const char *app_id);
void wm_desktop_icon_ex(const char *label, const char *icon, void (*open)(void *), void *arg, void (*context)(void *arg, int x, int y));

/* Keys that reach the window manager (from the keyboard driver, on the UI task).
 * mods: bit 0 shift, 1 sym, 2 ctrl, 3 alt (t5kbd). Returns true when handled. */
bool wm_key(uint32_t key, uint8_t mods);
/* True while a menu or an alert is open (safe to read from the keyboard task). */
bool wm_modal(void);

void wm_set_touch_lock(bool on);
bool wm_touch_locked(void);
lv_obj_t *wm_icon(lv_obj_t *parent, const char *name, int size_pt);   /* icons.c */
