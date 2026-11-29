// Tab5 desktop OS: boot. Brings up the lifted tab5os platform (board, storage, display,
// touch, LVGL pipeline), audio, the keyboard and the console, then starts the desktop.
#include <stdlib.h>
#include "esp_log.h"
#include "lvgl.h"
#include "t5_bsp/board.h"
#include "t5_bsp/panel.h"
#include "t5_core/event.h"
#include "t5_display/t5_display.h"
#include "t5_input/t5_touch.h"
#include "t5_storage/t5_storage.h"
#include "t5_time/t5_time.h"
#include "t5_ui/t5_ui.h"
#include "t5desk/app.h"
#include "t5desk/plat.h"
#include "t5desk/wm.h"
#include "t5kbd.h"
#include "console.h"
#include "sound.h"
#include "sensors.h"

static const char *TAG = "boot";
#define FW_VERSION "0.2.0"

static void step(const char *what, t5_err_t e)
{
    if (e == T5_OK) ESP_LOGI(TAG, "%s ok", what);
    else ESP_LOGE(TAG, "%s failed: %s", what, t5_err_str(e));
}

static void build(void *arg)
{
    (void)arg;
    desk_start();
}

/* Ctrl/Alt chords go to the window manager on the UI task; plain keys go to LVGL's keypad. */
typedef struct { uint32_t key; uint8_t mods; } chord_t;
static void chord_on_ui(void *p)
{
    chord_t *c = p;
    wm_key(c->key, c->mods);
    free(c);
}
static void key_event(const t5kbd_event_t *ev, void *arg)
{
    (void)arg;
    console_key_event(ev);
    if (!ev->down || !ev->key) return;
    bool chord = ev->mods & (T5KBD_MOD_CTRL | T5KBD_MOD_ALT);
    if (chord || ev->key == LV_KEY_ESC) {
        chord_t *c = malloc(sizeof *c);
        if (!c) return;
        c->key = ev->key;
        c->mods = ev->mods;
        if (t5_ui_async(chord_on_ui, c) != T5_OK) free(c);
    }
}

void app_main(void)
{
    step("events", t5_event_init());
    step("board", t5_bsp_bringup());
    step("time", t5_time_init());
    step("storage", t5_storage_init());
    t5_time_tz_load();
    step("panel", t5_bsp_panel_probe());
    step("display", t5_display_init());
    step("touch", t5_touch_init());
    step("ui", t5_ui_init());
    step("rotation 270", t5_ui_set_rotation(T5_ROT_270));   /* right way up above the keyboard */
    sound_init();
    sound_set_volume(plat_setting_get("volume", 60));
    step("keyboard", t5kbd_init());
    t5kbd_set_hook(key_event, NULL);
    sensors_start();
    step("desktop", t5_ui_sync(build, NULL, 8000));
    t5_display_set_brightness(plat_setting_get("bright", 80));
    t5_ui_reveal();                                          /* backlight on once the first frame is drawn */
    plat_sound("startup");
    console_start();
    ESP_LOGI(TAG, "BOOT tab5desk %s", FW_VERSION);
}
