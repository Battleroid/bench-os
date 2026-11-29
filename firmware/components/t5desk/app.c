// App registry and desktop start-up.
#include <stdio.h>
#include <string.h>
#include "t5desk/app.h"
#include "t5desk/lrt.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/wm.h"

#define MAX_APPS 32
static const app_t *s_apps[MAX_APPS];
static int s_n;

void app_register(const app_t *a)
{
    for (int i = 0; i < s_n; i++) if (!strcmp(s_apps[i]->id, a->id)) { s_apps[i] = a; return; }
    if (s_n < MAX_APPS) s_apps[s_n++] = a;
}

bool app_open(const char *id, const char *arg)
{
    for (int i = 0; i < s_n; i++)
        if (!strcmp(s_apps[i]->id, id)) { s_apps[i]->open(arg); return true; }
    return false;
}

int app_count(void) { return s_n; }
const app_t *app_at(int i) { return i >= 0 && i < s_n ? s_apps[i] : NULL; }

static void sys_open(void *arg) { app_open((const char *)arg, NULL); }

static void restart_answer(int b, void *arg) { (void)arg; if (b == 1) plat_restart(); }
static void restart_ask(void *arg)
{
    (void)arg;
    static const char *const btns[] = { "Cancel", "Restart" };
    wm_alert_kind(WM_CAUTION, "Restart the Tab5?", "Open windows close and unsaved notes are lost.", btns, 2, 1, restart_answer, NULL);
}

/* System menu: About, Control Panels, the apps, Restart. */
static void build_system_menu(void)
{
    wm_item_t it[24];
    int n = 0;
    memset(it, 0, sizeof it);
    it[n++] = (wm_item_t){ .label = "About Bench OS", .fn = sys_open, .arg = (void *)"about", .icon = "bench" };
    it[n++] = (wm_item_t){ 0 };
    it[n++] = (wm_item_t){ .label = "Control Panels", .icon = "panels", .sub = &PANELS_MENU };
    it[n++] = (wm_item_t){ .label = "Lua Apps", .icon = "lua", .sub = lua_apps_menu() };
    for (int i = 0; i < s_n && n < 21; i++)
        if (s_apps[i]->in_system_menu)
            it[n++] = (wm_item_t){ .label = s_apps[i]->name, .fn = sys_open, .arg = (void *)s_apps[i]->id, .icon = s_apps[i]->icon };
    it[n++] = (wm_item_t){ 0 };
    it[n++] = (wm_item_t){ .label = "Restart...", .fn = restart_ask, .icon = "bench" };
    wm_set_system_menu(it, n);
}

/* Desktop icons: volumes and Trash, each with a contextual menu on long-press. */
static void vol_open(void *arg) { app_open("files", arg); }
static void vol_info(void *arg) { char b[48]; snprintf(b, sizeof b, "info:%s", (const char *)arg); app_open("files", b); }
static void trash_empty(void *arg) { (void)arg; app_open("files", "trash:empty"); }
static void vol_eject(void *arg)
{
    const char *path = arg;
    static const char *const ok[] = { "OK" };
    if (plat_volume_eject(path)) {
        char m[96];
        snprintf(m, sizeof m, "You can remove the %s now.", strcmp(path, "/usb") ? "card" : "drive");
        wm_alert_kind(WM_NOTE, "Ejected.", m, ok, 1, 0, NULL, NULL);
    } else wm_alert_kind(WM_STOP, "It couldn't be ejected.", "A file on it may still be open, for example by the recorder.", ok, 1, 0, NULL, NULL);
}
static void vol_context(void *arg, int x, int y)
{
    const plat_volume_t *v;
    int nv = plat_volumes_all(&v);
    bool removable = false;
    for (int i = 0; i < nv; i++) if (!strcmp(v[i].path, arg)) removable = v[i].removable;
    wm_item_t it[] = { { .label = "Open", .fn = vol_open, .arg = arg }, { .label = "Get Info...", .fn = vol_info, .arg = arg },
                       { 0 }, { .label = "Eject", .fn = vol_eject, .arg = arg } };
    wm_context_menu(it, removable ? 4 : 2, x, y);
}
/* removable volumes: their icons follow what's plugged in */
static void vol_poll(lv_timer_t *t)
{
    (void)t;
    const plat_volume_t *v;
    int nv = plat_volumes_all(&v);
    for (int i = 0; i < nv; i++) if (v[i].removable) wm_desktop_icon_show(v[i].label, plat_volume_present(v[i].path));
}
static void trash_context(void *arg, int x, int y)
{
    (void)arg;
    wm_item_t it[] = { { .label = "Open", .fn = vol_open, .arg = (void *)"trash:" }, { 0 }, { .label = "Empty Trash...", .fn = trash_empty } };
    wm_context_menu(it, 3, x, y);
}
static void dash_open(void *arg) { (void)arg; app_open("dashboards", NULL); }

static void open_start(lv_timer_t *t) { (void)t; app_open("dashboards", NULL); }

void desk_start(void)
{
    app_about_register();
    app_panels_register();
    app_notes_register();
    app_dashboards_register();
    app_files_register();
    app_recorder_register();
    app_camera_register();
    app_luatools_register();
    static bool icons_done;
    if (!icons_done) {
        icons_done = true;
        const plat_volume_t *v;
        int nv = plat_volumes_all(&v);
        for (int i = 0; i < nv; i++) wm_desktop_icon_ex(v[i].label, v[i].icon, vol_open, (void *)v[i].path, vol_context);
        wm_desktop_icon("Dashboards", "dashboards", dash_open, NULL);
        wm_desktop_icon_ex("Trash", "trash", vol_open, (void *)"trash:", trash_context);
        lv_timer_create(vol_poll, 2000, NULL);
        vol_poll(NULL);
    }
    lrt_install_samples();
    build_system_menu();
    wm_init();
    wm_set_wallpaper(plat_setting_get("wall", 0));
    /* the bench dashboard opens once the sensor service has had a moment to find sensors */
    lv_timer_t *t = lv_timer_create(open_start, 1500, NULL);
    lv_timer_set_repeat_count(t, 1);
}

static void restart_async(void *p)
{
    (void)p;
    wm_rebuild();
    wm_set_wallpaper(plat_setting_get("wall", 0));
    app_open("panels", "display");
}

void desk_restart(void) { plat_ui_async(restart_async, NULL); }
