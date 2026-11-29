#pragma once
/* Shared between wm.c (windows, desktop) and menu.c (menubar, menus, balloons). */
#include "t5desk/wm.h"

#define TB_PT     22      /* title bar */
#define BOX_PT    15      /* title-bar boxes */
#define FRAME_PT  4       /* face around the content */
#define INFO_PT   15      /* item-count strip */
#define MENU_PT   20      /* menubar */
#define STRIP_PT  20      /* control strip and window tabs */
#define GROW_PT   12
#define MOD_CTRL  0x04

struct wm_win {
    lv_obj_t *obj, *tb, *title, *stripe_l, *stripe_r, *bclose, *bzoom, *bcoll, *info, *content, *grow;
    lv_obj_t *tab;                  /* bottom-edge tab while a pop-up window */
    wm_win_cfg_t cfg;
    char title_s[64], info_s[96];
    int x, y, w, h;                 /* points, normal geometry */
    bool collapsed, zoomed, closing, hidden;   /* hidden: its app is hidden */
    bool popup, popped;             /* pop-up window (tab at the bottom), and whether it's open */
    int tab_x;                      /* points: where the tab rests along the bottom edge */
    wm_win_t *next;
};

extern lv_obj_t *s_desk, *s_winlayer;
extern wm_win_t *s_wins;

lv_obj_t *wm__plain(lv_obj_t *parent, int x, int y, int w, int h, uint32_t bg);
wm_win_t *wm__win_of(lv_obj_t *o);
bool wm__visible(wm_win_t *w);
void wm__show_app(const char *app, bool show);   /* hide / show every window of an app */
void wm__set_popup(wm_win_t *w, bool popup);

/* menu.c */
void wm__menubar_build(void);
void wm__menubar_refresh(void);
bool wm__menus_key(uint32_t key);   /* true when a menu was open and took the key */
void wm__menus_reset(void);         /* after the desktop is rebuilt */
void wm__balloon_check(lv_obj_t *pressed);
bool wm__icon_buf(const void *buf);   /* one of the shared icon renders (icons.c) */
