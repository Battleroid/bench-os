// Sound Meter: the level at the Tab5's microphones, in dBFS (0 is the loudest the converter can
// take; a quiet room is around -60). A big number, a bar, the peak in the last few seconds and
// the last minute as a chart. The microphone only listens while the meter is showing (and the
// mic indicator says so); it can't while Sound Recorder is using it.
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

#define FLOOR_DB -80.f
static struct {
    wm_win_t *w;
    lv_obj_t *big, *bar, *peak, *status;
    lv_timer_t *tick;
    float peak_db;
    uint32_t peak_ms;
} S;

static void on_tick(lv_timer_t *t)
{
    (void)t;
    if (!wm_showing(S.w)) return;
    plat_mic_meter();                                         /* keep listening while showing */
    int ch = tsdb_find("mic.level");
    float v;
    uint32_t ts, now = plat_ms();
    char b[48];
    if (ch < 0 || !tsdb_last(ch, &v, &ts) || (int32_t)(now - ts) > 1500) {
        lv_label_set_text(S.big, "--");
        ui_usage_set(S.bar, 0, 0);
        lv_label_set_text(S.status, "Waiting for the microphone (Sound Recorder may be using it)");
        return;
    }
    snprintf(b, sizeof b, "%.0f", v);
    lv_label_set_text(S.big, b);
    float f = (v - FLOOR_DB) / -FLOOR_DB;
    ui_usage_set(S.bar, (int)(LV_CLAMP(0.f, f, 1.f) * 1000), 0);
    if (v > S.peak_db || (int32_t)(now - S.peak_ms) > 3000) { S.peak_db = v; S.peak_ms = now; }
    snprintf(b, sizeof b, "Peak %.0f dBFS", S.peak_db);
    lv_label_set_text(S.peak, b);
    lv_label_set_text(S.status, v > -10 ? "Loud: close to the most the microphones take" : v > -40 ? "Talking, music" : v > -60 ? "A quiet room" : "Very quiet");
}
static void closed(wm_win_t *w) { (void)w; if (S.tick) lv_timer_delete(S.tick); memset(&S, 0, sizeof S); }

static void meter_open(const char *arg)
{
    (void)arg;
    if (S.w) { wm_focus(S.w); return; }
    wm_win_cfg_t c = { .title = "Sound Meter", .x = -1, .w = 380, .h = 270, .app_name = "Sound Meter", .on_close = closed };
    S.w = wm_window(&c);
    lv_obj_t *b = wm_content(S.w);
    ui_flex(b, LV_FLEX_FLOW_COLUMN, 6, 10);
    lv_obj_t *top = lv_obj_create(b);
    lv_obj_remove_style_all(top);
    lv_obj_set_size(top, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(top, LV_FLEX_FLOW_ROW, 8, 0);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    S.big = ui_label(top, "--", T5F_HERO, C_INK);
    ui_label(top, "dBFS", T5F_UI, C_INK2);
    lv_obj_t *sp = lv_obj_create(top);
    lv_obj_remove_style_all(sp);
    lv_obj_set_size(sp, 1, 1);
    lv_obj_set_flex_grow(sp, 1);
    S.peak = ui_label(top, "", T5F_META, C_INK2);
    S.bar = ui_usage(b, 340);
    lv_obj_set_width(S.bar, LV_PCT(100));
    S.status = ui_label(b, "", T5F_BODY, C_INK2);
    lv_obj_t *ch = lv_obj_create(b);
    lv_obj_remove_style_all(ch);
    lv_obj_set_width(ch, LV_PCT(100));
    lv_obj_set_flex_grow(ch, 1);
    pc_cfg_t pc = { .type = PC_LINE, .ns = 1, .window_s = 60 };
    snprintf(pc.ch[0], sizeof pc.ch[0], "mic.level");
    lv_obj_t *chart = pchart_create(ch, &pc);
    lv_obj_set_size(chart, LV_PCT(100), LV_PCT(100));
    S.peak_db = -200;
    S.tick = lv_timer_create(on_tick, 200, NULL);
    on_tick(NULL);
}

static const app_t METER = { "meter", "Sound Meter", "meter", meter_open, APP_APPLICATION };
void app_meter_register(void) { app_register(&METER); }
