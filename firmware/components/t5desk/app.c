// App registry and desktop start-up.
#include <string.h>
#include "t5desk/app.h"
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
static void icon_open(void *arg) { app_open((const char *)arg, NULL); }

static void restart_answer(int b, void *arg) { (void)arg; if (b == 1) plat_restart(); }
static void restart_ask(void *arg)
{
    (void)arg;
    static const char *const btns[] = { "Cancel", "Restart" };
    wm_alert("Restart the Tab5?", "Open windows close and unsaved notes are lost.", btns, 2, 1, restart_answer, NULL);
}

static void populate(void)
{
    for (int i = 0; i < s_n; i++)
        if (s_apps[i]->in_system_menu) wm_add_system_item(s_apps[i]->name, sys_open, (void *)s_apps[i]->id);
    wm_add_system_item("Restart...", restart_ask, NULL);
}

static void open_start(lv_timer_t *t) { (void)t; app_open("dashboards", NULL); }

void desk_start(void)
{
    app_about_register();
    app_panels_register();
    app_notes_register();
    app_dashboards_register();
    /* later milestones register more here (dashboards, files, recorder, lua) */
    static bool icons_done;
    if (!icons_done) {
        icons_done = true;
        const plat_volume_t *v;
        int nv = plat_volumes(&v);
        for (int i = 0; i < nv; i++) wm_desktop_icon(v[i].label, v[i].icon, icon_open, (void *)"files");
        wm_desktop_icon("Dashboards", "dashboards", icon_open, (void *)"dashboards");
        wm_desktop_icon("Trash", "trash", icon_open, (void *)"files");
        populate();
    }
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
    app_open("panels", NULL);
}

void desk_restart(void) { plat_ui_async(restart_async, NULL); }
