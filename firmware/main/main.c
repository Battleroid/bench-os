// Tab5 desktop OS: boot. Brings up the lifted tab5os platform (display, touch,
// LVGL pipeline), then hands the screen to the desktop (desk.c).
#include "esp_log.h"
#include "t5_bsp/board.h"
#include "t5_bsp/panel.h"
#include "t5_core/event.h"
#include "t5_display/t5_display.h"
#include "t5_input/t5_touch.h"
#include "t5_storage/t5_storage.h"
#include "t5_ui/t5_ui.h"
#include "desk.h"
#include "console.h"
#include "t5kbd.h"

static const char *TAG = "boot";

static void step(const char *what, t5_err_t e)
{
    if (e == T5_OK) ESP_LOGI(TAG, "%s ok", what);
    else ESP_LOGE(TAG, "%s failed: %s", what, t5_err_str(e));
}

static void build(void *arg)
{
    (void)arg;
    desk_create();
}

void app_main(void)
{
    step("events", t5_event_init());
    step("board", t5_bsp_bringup());
    step("storage", t5_storage_init());
    step("panel", t5_bsp_panel_probe());
    step("display", t5_display_init());
    step("touch", t5_touch_init());
    step("ui", t5_ui_init());
    step("rotation 270", t5_ui_set_rotation(T5_ROT_270));   /* right way up above the keyboard */
    step("desktop", t5_ui_sync(build, NULL, 5000));
    t5_ui_reveal();                                            /* backlight on once the first frame is drawn */
    t5_ui_show_stats(true);
    step("keyboard", t5kbd_init());
    console_start();
    ESP_LOGI(TAG, "BOOT tab5desk %s", "0.0.1");
}
