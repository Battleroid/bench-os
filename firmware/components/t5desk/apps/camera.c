// Camera: live preview from the Tab5's camera, pictures (JPEG) and movies (Motion JPEG in
// AVI) to the microSD card's DCIM folder. The device work is behind plat_camera_*.
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "t5desk/app.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

static struct {
    wm_win_t *w;
    lv_obj_t *view, *shoot, *rec, *status;
    lv_timer_t *tick;
    bool open, busy;
    char last[64];
} C;

static void next_name(char *out, size_t n, const char *ext)
{
    time_t t = time(NULL);
    if (t > 1700000000) {
        struct tm tm;
        localtime_r(&t, &tm);
        char stamp[32];
        strftime(stamp, sizeof stamp, "%Y-%m-%d %H%M%S", &tm);
        snprintf(out, n, "/sd/DCIM/%s %s.%s", !strcmp(ext, "jpg") ? "Picture" : "Movie", stamp, ext);
    } else snprintf(out, n, "/sd/DCIM/%s %lu.%s", !strcmp(ext, "jpg") ? "Picture" : "Movie", (unsigned long)(plat_ms() / 1000), ext);
}

static void paint(void)
{
    if (!C.w) return;
    bool recording = plat_camera_recording();
    lv_label_set_text(lv_obj_get_child(C.rec, 0), recording ? "Stop" : "Record");
    if (!C.open || C.busy || recording) lv_obj_add_state(C.shoot, LV_STATE_DISABLED); else lv_obj_remove_state(C.shoot, LV_STATE_DISABLED);
    if (!C.open || C.busy) lv_obj_add_state(C.rec, LV_STATE_DISABLED); else lv_obj_remove_state(C.rec, LV_STATE_DISABLED);
    char b[96];
    if (!C.open) snprintf(b, sizeof b, "Starting the camera...");
    else if (recording) { char s[48]; plat_camera_status(s, sizeof s); snprintf(b, sizeof b, "Recording \xc2\xb7 %s", s); }
    else if (C.last[0]) snprintf(b, sizeof b, "Saved \"%s\"", C.last);
    else plat_camera_status(b, sizeof b);
    lv_label_set_text(C.status, b);
    lv_obj_set_style_text_color(C.status, lv_color_hex(recording ? C_DOWN : C_INK), 0);
}
static void on_tick(lv_timer_t *t) { (void)t; paint(); }

static void opened(bool ok, const char *msg, void *arg)
{
    (void)arg;
    if (!C.w) { plat_camera_close(); return; }
    C.open = ok;
    if (!ok) {
        static const char *const btn[] = { "OK" };
        wm_alert_kind(WM_STOP, "The camera isn't available.", msg, btn, 1, 0, NULL, NULL);
    }
    paint();
}
static void saved(bool ok, const char *msg, void *arg)
{
    const char *path = arg;
    C.busy = false;
    if (ok) { const char *s = strrchr(path, '/'); snprintf(C.last, sizeof C.last, "%s", s ? s + 1 : path); plat_sound("click"); }
    else {
        static const char *const btn[] = { "OK" };
        wm_alert_kind(WM_STOP, "That didn't work.", msg, btn, 1, 0, NULL, NULL);
    }
    paint();
}

static char s_path[160];
static void on_shoot(lv_event_t *e)
{
    (void)e;
    if (!C.open || C.busy || !plat_volume_present("/sd")) {
        if (!plat_volume_present("/sd")) {
            static const char *const btn[] = { "OK" };
            wm_alert_kind(WM_NOTE, "Put a microSD card in first.", "Pictures and movies go to the card's DCIM folder.", btn, 1, 0, NULL, NULL);
        }
        return;
    }
    next_name(s_path, sizeof s_path, "jpg");
    C.busy = true;
    plat_sound("trash");          /* the shutter: a short noise burst */
    plat_camera_photo(s_path, saved, s_path);
    paint();
}
static void on_record(lv_event_t *e)
{
    (void)e;
    if (!C.open || C.busy) return;
    bool start = !plat_camera_recording();
    if (start && !plat_volume_present("/sd")) {
        static const char *const btn[] = { "OK" };
        wm_alert_kind(WM_NOTE, "Put a microSD card in first.", "Pictures and movies go to the card's DCIM folder.", btn, 1, 0, NULL, NULL);
        return;
    }
    if (start) next_name(s_path, sizeof s_path, "avi");
    C.busy = true;
    plat_sound(start ? "record" : "click");
    plat_camera_record(s_path, start, saved, s_path);
    paint();
}
static void on_folder(lv_event_t *e) { (void)e; app_open("files", "/sd/DCIM"); }

static void closed(wm_win_t *w)
{
    (void)w;
    if (plat_camera_recording()) plat_camera_record(NULL, false, NULL, NULL);
    plat_camera_close();
    if (C.tick) lv_timer_delete(C.tick);
    memset(&C, 0, sizeof C);
}

static void camera_open(const char *arg)
{
    (void)arg;
    if (C.w) { wm_focus(C.w); return; }
    wm_win_cfg_t c = { .title = "Camera", .x = -1, .w = 420, .h = 320, .app_name = "Camera", .on_close = closed };
    C.w = wm_window(&c);
    lv_obj_t *b = wm_content(C.w);
    ui_flex(b, LV_FLEX_FLOW_COLUMN, 8, 8);
    C.view = lv_obj_create(b);
    lv_obj_remove_style_all(C.view);
    lv_obj_set_width(C.view, LV_PCT(100));
    lv_obj_set_flex_grow(C.view, 1);
    lv_obj_set_style_bg_color(C.view, lv_color_hex(0x101010), 0);
    lv_obj_set_style_bg_opa(C.view, LV_OPA_COVER, 0);
    lv_obj_remove_flag(C.view, LV_OBJ_FLAG_SCROLLABLE);
    ui_bevel(C.view, true);
    lv_obj_t *row = lv_obj_create(b);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(row, LV_FLEX_FLOW_ROW, 10, 0);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    C.status = ui_label(row, "", T5F_BODY, C_INK);
    lv_obj_set_flex_grow(C.status, 1);
    lv_label_set_long_mode(C.status, LV_LABEL_LONG_MODE_DOTS);
    ui_button(row, "Folder", false, on_folder, NULL);
    C.rec = ui_button(row, "Record", false, on_record, NULL);
    C.shoot = ui_button(row, "Take Picture", true, on_shoot, NULL);
    wm_help(C.shoot, "Take Picture", "Saves a JPEG to the card's DCIM folder.");
    wm_help(C.rec, "Record", "Records a movie (Motion JPEG, 1280 x 720) until you tap Stop.");
    C.tick = lv_timer_create(on_tick, 1000, NULL);
    /* the view takes the frame's shape (16:9), so the preview fills it rather than letterboxing;
     * the window grows or shrinks to match */
    lv_obj_update_layout(C.view);
    lv_obj_set_flex_grow(C.view, 0);
    int edge = 2 * ui_hair(), k = (lv_obj_get_width(C.view) - edge) * 16 / 1280;   /* the preview scales in 1/16ths of 1280 x 720 */
    if (k < 1) k = 1;
    lv_obj_set_size(C.view, 1280 * k / 16 + edge, 720 * k / 16 + edge);
    lv_obj_set_style_align(C.view, LV_ALIGN_CENTER, 0);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    wm_fit_height(C.w);
    lv_obj_update_layout(C.view);
    paint();
    plat_camera_open(C.view, opened, NULL);
}

static const app_t CAMERA = { "camera", "Camera", "camera", camera_open, true };
void app_camera_register(void) { app_register(&CAMERA); }
