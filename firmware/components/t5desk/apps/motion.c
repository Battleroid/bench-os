// Motion: the Tab5's own 6-axis sensor (BMI270). A bubble level from pitch and roll, the
// acceleration and rotation on each axis, and the rotation over the last minute.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "t5desk/app.h"
#include "t5desk/pchart.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/tsdb.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

#define WELL_PT 150
#define BUBBLE_PT 22
static const char *const IDS[6] = { "imu.ax", "imu.ay", "imu.az", "imu.gx", "imu.gy", "imu.gz" };
static const char *const NAMES[6] = { "Accel X", "Accel Y", "Accel Z", "Rotation X", "Rotation Y", "Rotation Z" };
static struct {
    wm_win_t *w;
    lv_obj_t *well, *bubble, *angles, *vals[6], *status;
    lv_timer_t *tick;
} M;

static bool latest(const char *id, float *v)
{
    int ch = tsdb_find(id);
    uint32_t t;
    return ch >= 0 && tsdb_last(ch, v, &t) && (int32_t)(plat_ms() - t) < 2000;
}
static void on_tick(lv_timer_t *t)
{
    (void)t;
    if (!wm_showing(M.w)) return;
    tsdb_touch(tsdb_find("imu.pitch"));
    float pitch, roll;
    bool have = latest("imu.pitch", &pitch) && latest("imu.roll", &roll);
    char b[64];
    if (!have) {
        lv_label_set_text(M.angles, "No motion sensor reading yet");
        lv_obj_add_flag(M.bubble, LV_OBJ_FLAG_HIDDEN);
    } else {
        /* the bubble floats to the high side: 1 pt of travel per degree, up to the well's edge */
        float r = PT(WELL_PT - BUBBLE_PT) / 2.f, dx = -roll / 30.f * r, dy = pitch / 30.f * r, d = sqrtf(dx * dx + dy * dy);
        if (d > r) { dx *= r / d; dy *= r / d; }
        lv_obj_align(M.bubble, LV_ALIGN_CENTER, (int)dx, (int)dy);
        lv_obj_remove_flag(M.bubble, LV_OBJ_FLAG_HIDDEN);
        bool level = fabsf(pitch) < 1 && fabsf(roll) < 1;
        lv_obj_set_style_bg_color(M.bubble, lv_color_hex(level ? C_OK : C_S1), 0);
        snprintf(b, sizeof b, "Pitch %.1f\xc2\xb0 \xc2\xb7 Roll %.1f\xc2\xb0%s", pitch, roll, level ? " \xc2\xb7 level" : "");
        lv_label_set_text(M.angles, b);
    }
    for (int i = 0; i < 6; i++) {
        float v;
        if (latest(IDS[i], &v)) snprintf(b, sizeof b, i < 3 ? "%+.3f g" : "%+.1f \xc2\xb0/s", v);
        else snprintf(b, sizeof b, "--");
        lv_label_set_text(M.vals[i], b);
    }
}
static void closed(wm_win_t *w) { (void)w; if (M.tick) lv_timer_delete(M.tick); memset(&M, 0, sizeof M); }

static void motion_open(const char *arg)
{
    (void)arg;
    if (M.w) { wm_focus(M.w); return; }
    wm_win_cfg_t c = { .title = "Motion", .x = -1, .w = 470, .h = 300, .app_name = "Motion", .on_close = closed };
    M.w = wm_window(&c);
    lv_obj_t *b = wm_content(M.w);
    ui_flex(b, LV_FLEX_FLOW_ROW, 12, 10);

    lv_obj_t *left = lv_obj_create(b);
    lv_obj_remove_style_all(left);
    lv_obj_set_size(left, PT(WELL_PT), LV_SIZE_CONTENT);
    ui_flex(left, LV_FLEX_FLOW_COLUMN, 6, 0);
    lv_obj_set_flex_align(left, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    M.well = lv_obj_create(left);                             /* the level: a round well with rings */
    lv_obj_remove_style_all(M.well);
    lv_obj_set_size(M.well, PT(WELL_PT), PT(WELL_PT));
    lv_obj_set_style_radius(M.well, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(M.well, lv_color_hex(0xe8f2e0), 0);
    lv_obj_set_style_bg_opa(M.well, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(M.well, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(M.well, ui_line(), 0);
    lv_obj_remove_flag(M.well, LV_OBJ_FLAG_SCROLLABLE);
    for (int k = 0; k < 2; k++) {
        lv_obj_t *ring = lv_obj_create(M.well);
        lv_obj_remove_style_all(ring);
        int d = k ? PT(BUBBLE_PT + 8) : PT(WELL_PT / 2);
        lv_obj_set_size(ring, d, d);
        lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_color(ring, lv_color_hex(C_SH), 0);
        lv_obj_set_style_border_width(ring, ui_hair(), 0);
        lv_obj_center(ring);
    }
    M.bubble = lv_obj_create(M.well);
    lv_obj_remove_style_all(M.bubble);
    lv_obj_set_size(M.bubble, PT(BUBBLE_PT), PT(BUBBLE_PT));
    lv_obj_set_style_radius(M.bubble, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(M.bubble, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(M.bubble, lv_color_hex(C_INK), 0);
    lv_obj_set_style_border_width(M.bubble, ui_hair(), 0);
    lv_obj_center(M.bubble);
    M.angles = ui_label(left, "", T5F_META, C_INK);
    lv_obj_set_style_text_align(M.angles, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(M.angles, PT(WELL_PT + 20));

    lv_obj_t *right = lv_obj_create(b);
    lv_obj_remove_style_all(right);
    lv_obj_set_height(right, LV_PCT(100));
    lv_obj_set_flex_grow(right, 1);
    ui_flex(right, LV_FLEX_FLOW_COLUMN, 4, 0);
    lv_obj_t *g = ui_group(right, "Readings", false);
    for (int i = 0; i < 6; i++) {
        lv_obj_t *slot = ui_labeled(g, NAMES[i], 80);
        lv_obj_set_style_min_height(lv_obj_get_parent(slot), PT(16), 0);
        M.vals[i] = ui_label(slot, "--", T5F_META, C_INK);
    }
    lv_obj_t *ch = lv_obj_create(right);
    lv_obj_remove_style_all(ch);
    lv_obj_set_width(ch, LV_PCT(100));
    lv_obj_set_flex_grow(ch, 1);
    pc_cfg_t pc = { .type = PC_LINE, .ns = 3, .window_s = 60 };
    for (int i = 0; i < 3; i++) snprintf(pc.ch[i], sizeof pc.ch[i], "%s", IDS[3 + i]);
    lv_obj_t *chart = pchart_create(ch, &pc);
    lv_obj_set_size(chart, LV_PCT(100), LV_PCT(100));
    M.tick = lv_timer_create(on_tick, 100, NULL);
    on_tick(NULL);
}

static const app_t MOTION = { "motion", "Motion", "motion", motion_open, APP_APPLICATION };
void app_motion_register(void) { app_register(&MOTION); }
