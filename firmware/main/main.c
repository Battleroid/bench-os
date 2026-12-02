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
#include "t5_camera/camera.h"
#include "t5_usb/usb.h"
#include "t5_wifi/wifi.h"
#include "t5_battery/battery.h"
#include "t5_ui/plane.h"
#include "t5_time/t5_time.h"
#include "t5_ui/t5_ui.h"
#include "t5desk/app.h"
#include "t5desk/plat.h"
#include "t5desk/wm.h"
#include "t5kbd.h"
#include "console.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sound.h"
#include "sensors.h"
#include "t5_imu/t5_imu.h"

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
/* Chords always go to the window manager; while a menu or alert is open, so do the keys that
 * drive it (Esc, Enter, arrows). Everything else types into the focused field. */
static void wake_ui(void *arg) { (void)arg; desk_wake(); }
/* raw keys for a game (plat_raw_keys): every press and release, modifiers included */
static volatile plat_key_fn s_raw_fn;
static void *volatile s_raw_arg;
void plat_raw_keys(plat_key_fn fn, void *arg) { s_raw_arg = arg; s_raw_fn = fn; }
/* the console's gamekey: a press and release for whatever has the raw keys */
bool raw_key_inject(uint32_t key)
{
    plat_key_fn raw = s_raw_fn;
    if (!raw) return false;
    raw(key, 0, true, s_raw_arg);
    vTaskDelay(pdMS_TO_TICKS(120));
    raw(key, 0, false, s_raw_arg);
    return true;
}

static bool key_event(const t5kbd_event_t *ev, void *arg)
{
    (void)arg;
    console_key_event(ev);
    if (desk_asleep()) {                       /* a key wakes the display, and does nothing else */
        if (ev->down) t5_ui_async(wake_ui, NULL);
        return true;
    }
    static uint8_t last_mods;
    uint8_t mod = (uint8_t)(ev->key ? 0 : (ev->mods ^ last_mods));   /* a modifier: the bit that changed */
    last_mods = ev->mods;
    plat_key_fn raw = s_raw_fn;
    if (raw) { raw(ev->key, mod, ev->down, s_raw_arg); return true; }
    if (!ev->key) return false;
    bool chord = ev->mods & (T5KBD_MOD_CTRL | T5KBD_MOD_ALT);
    uint32_t k = ev->key;
    bool nav = k == LV_KEY_ESC || k == LV_KEY_ENTER || k == LV_KEY_UP || k == LV_KEY_DOWN || k == LV_KEY_LEFT || k == LV_KEY_RIGHT;
    if (!chord && !(nav && wm_modal())) return false;
    if (!ev->down) return true;
    chord_t *c = malloc(sizeof *c);
    if (!c) return true;
    c->key = k;
    c->mods = ev->mods;
    if (t5_ui_async(chord_on_ui, c) != T5_OK) free(c);
    return true;
}

/* Camera host hooks, as tab5os's board_media.c. */
static int media_rotation(void) { return (int)t5_ui_rotation() * 90; }
static void media_ui_call(void (*fn)(void *), void *arg)
{
    if (t5_ui_on_ui_task()) { fn(arg); return; }
    t5_ui_lock();
    fn(arg);
    t5_ui_unlock();
}
static void media_wire(void)
{
    const t5_camera_host_t host = {
        .rotation_deg = media_rotation,
        .on_ui_task = t5_ui_on_ui_task,
        .lend_ram = t5_ui_lend_internal,
        .reclaim_ram = t5_ui_reclaim_internal,
        .ui_call = media_ui_call,
        .plane_show = t5_ui_plane_create,
    };
    t5_camera_set_host(&host);
    t5_ui_reserve_internal();
    /* the JPEG decoder service (pictures and movies need it, not only the camera): cheap, the
     * sensor itself stays off until an app opens it */
    if (t5_camera_init() != T5_OK) ESP_LOGW(TAG, "JPEG decoder service didn't start");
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
    /* Camera and USB host (lifted from tab5os). The camera's encoder borrows the UI's internal
     * draw block, so that's reserved before the UI starts. */
    media_wire();                /* the camera itself starts when an app first opens it */
    step("usb", t5_usb_init());
    step("ui", t5_ui_init());
    step("rotation 270", t5_ui_set_rotation(T5_ROT_270));   /* right way up above the keyboard */
    t5_ui_set_auto_rotate(false);                           /* fixed: the keyboard sets which way is up */
    sound_init();
    sound_set_volume(plat_setting_get("volume", 60));
    step("keyboard", t5kbd_init());
    t5kbd_set_hook(key_event, NULL);
    sensors_start();
    step("battery", t5_battery_init());                     /* the INA226 gauge, 1 Hz */
    step("imu", t5_imu_start());                            /* the BMI270 (6-axis); onboard.c publishes it */
    onboard_start();
    step("desktop", t5_ui_sync(build, NULL, 8000));
    t5_display_set_brightness(plat_setting_get("bright", 80));
    t5_ui_reveal();                                          /* backlight on once the first frame is drawn */
    plat_wifi_antenna(plat_setting_get("wifi_ext_ant", 0));  /* boot defaults chose the built-in one */
    step("wifi", t5_wifi_init());                            /* after NVS (settings above) and the SD card */
    plat_sound("startup");
    console_start();
    ESP_LOGI(TAG, "BOOT tab5desk %s", FW_VERSION);
}
