// Media Player (sound and video files: WAV, MP3, Motion-JPEG AVI) and Sound Recorder. Portable:
// the playing and recording are behind plat_media_* and plat_srec_*.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "t5desk/app.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

static const char *const OK1[] = { "OK" };
static void mmss(uint32_t ms, char *b, size_t n)
{
    uint32_t s = ms / 1000;
    if (s >= 3600) snprintf(b, n, "%u:%02u:%02u", (unsigned)(s / 3600), (unsigned)(s / 60 % 60), (unsigned)(s % 60));
    else snprintf(b, n, "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
}
static bool media_ext(const char *n)
{
    const char *d = strrchr(n, '.');
    return d && (!strcasecmp(d, ".wav") || !strcasecmp(d, ".mp3") || !strcasecmp(d, ".avi"));
}
static lv_obj_t *mrow(lv_obj_t *parent, int gap)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(r, LV_FLEX_FLOW_ROW, gap, 0);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return r;
}

/* ---- Media Player --------------------------------------------------------------------------------- */
#define PL_MAX 64
static PSRAM_BSS struct {
    wm_win_t *w;
    lv_obj_t *stage, *art, *title, *info, *pos, *dur, *seek, *play, *list;
    lv_timer_t *tick;
    char dir[160], files[PL_MAX][64];
    int nfiles, cur;
    uint32_t dur_ms;
    bool dragging, video;
} MPL;

static void pl_paint_list(void)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(MPL.list); i++) {
        lv_obj_t *r = lv_obj_get_child(MPL.list, (int32_t)i);
        bool on = (int)i == MPL.cur;
        lv_obj_set_style_bg_opa(r, on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_t *l = lv_obj_get_child(r, -1);
        if (l) lv_obj_set_style_text_color(l, lv_color_hex(C_INK), 0);           /* black on the light highlight */
    }
}
static void pl_set_play_label(bool playing)
{
    lv_obj_t *l = lv_obj_get_child(MPL.play, 0);
    if (l) lv_label_set_text(l, playing ? "Pause" : "Play");
}
static bool pl_play(int i)
{
    if (i < 0 || i >= MPL.nfiles) return false;
    MPL.cur = i;
    char path[240], err[96];
    snprintf(path, sizeof path, "%s/%s", MPL.dir, MPL.files[i]);
    if (MPL.art) lv_obj_remove_flag(MPL.art, LV_OBJ_FLAG_HIDDEN);
    plat_media_info_t in;
    lv_label_set_text(MPL.title, MPL.files[i]);
    pl_paint_list();
    if (!plat_media_open(path, MPL.stage, &in, err, sizeof err)) {
        wm_alert_kind(WM_STOP, "This file can't be played.", err, OK1, 1, 0, NULL, NULL);
        lv_label_set_text(MPL.info, "");
        pl_set_play_label(false);
        return false;
    }
    MPL.video = in.video;
    if (in.video && MPL.art) lv_obj_add_flag(MPL.art, LV_OBJ_FLAG_HIDDEN);
    MPL.dur_ms = in.duration_ms;
    const char *d = strrchr(MPL.files[i], '.');
    char b[80];
    if (in.video) snprintf(b, sizeof b, "Movie \xc2\xb7 %d x %d \xc2\xb7 %d frames a second", in.w, in.h, in.fps);
    else snprintf(b, sizeof b, "%s \xc2\xb7 %.1f kHz %s", d && !strcasecmp(d, ".mp3") ? "MP3" : "WAV", in.rate / 1000.0, in.channels > 1 ? "stereo" : "mono");
    lv_label_set_text(MPL.info, b);
    mmss(in.duration_ms, b, sizeof b);
    lv_label_set_text(MPL.dur, b);
    ui_slider_set_range(MPL.seek, 0, (int)LV_MAX(1, in.duration_ms / 1000));
    ui_slider_set(MPL.seek, 0);
    pl_set_play_label(true);
    plat_media_volume(plat_setting_get("mvol", 100));
    return true;
}
static void pl_load_dir(const char *dir)
{
    snprintf(MPL.dir, sizeof MPL.dir, "%s", dir);
    MPL.nfiles = 0;
    char real[220];
    plat_path(dir, real, sizeof real);
    DIR *dd = opendir(real);
    struct dirent *de;
    while (dd && (de = readdir(dd)) && MPL.nfiles < PL_MAX)
        if (de->d_name[0] != '.' && media_ext(de->d_name)) snprintf(MPL.files[MPL.nfiles++], sizeof MPL.files[0], "%s", de->d_name);
    if (dd) closedir(dd);
    qsort(MPL.files, MPL.nfiles, sizeof MPL.files[0], (int (*)(const void *, const void *))strcasecmp);
}
static void pl_row_click(lv_event_t *e) { pl_play((int)(intptr_t)lv_event_get_user_data(e)); }
static void pl_build_list(void)
{
    lv_obj_clean(MPL.list);
    for (int i = 0; i < MPL.nfiles; i++) {
        lv_obj_t *r = mrow(MPL.list, 6);
        lv_obj_set_height(r, PT(20));
        lv_obj_set_style_pad_hor(r, PT(4), 0);
        lv_obj_set_style_bg_color(r, lv_color_hex(C_THUMB), 0);
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(r, pl_row_click, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        const char *d = strrchr(MPL.files[i], '.');
        lv_obj_t *ic = wm_icon(r, d && !strcasecmp(d, ".avi") ? "media" : "speaker", 12);
        lv_obj_remove_flag(ic, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t *l = ui_label(r, MPL.files[i], T5F_BODY, C_INK);
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_width(l, 1);                                   /* the width comes from flex_grow: one line, cut with ... */
        lv_obj_set_flex_grow(l, 1);
    }
    if (!MPL.nfiles) {
        lv_obj_t *l = ui_label(MPL.list, "No sound or movie files here. Put music in the Music folder on the microSD card.", T5F_META, C_INK2);
        lv_obj_set_width(l, LV_PCT(100));
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    }
    pl_paint_list();
}
static void on_play(lv_event_t *e)
{
    (void)e;
    uint32_t p;
    int st = plat_media_state(&p);
    if (st == PM_PLAYING) { plat_media_pause(true); pl_set_play_label(false); }
    else if (st == PM_PAUSED) { plat_media_pause(false); pl_set_play_label(true); }
    else if (st == PM_ENDED) { plat_media_seek(0); pl_set_play_label(true); }
    else pl_play(MPL.cur >= 0 ? MPL.cur : 0);
}
static void on_prev(lv_event_t *e)
{
    (void)e;
    uint32_t p;
    plat_media_state(&p);
    if (p > 3000) plat_media_seek(0); else pl_play(MPL.cur > 0 ? MPL.cur - 1 : 0);
}
static void on_next(lv_event_t *e) { (void)e; if (MPL.cur + 1 < MPL.nfiles) pl_play(MPL.cur + 1); }
static void on_seek_press(lv_event_t *e) { (void)e; MPL.dragging = true; }
static void on_seek_release(lv_event_t *e) { (void)e; MPL.dragging = false; plat_media_seek((uint32_t)ui_slider_get(MPL.seek) * 1000); }
static void on_mvol(lv_event_t *e)
{
    int v = ui_slider_get(lv_event_get_current_target_obj(e));
    plat_setting_set("mvol", v);
    plat_media_volume(v);
}
static void pl_tick(lv_timer_t *t)
{
    (void)t;
    uint32_t p;
    int st = plat_media_state(&p);
    char b[16];
    mmss(p, b, sizeof b);
    lv_label_set_text(MPL.pos, b);
    if (!MPL.dragging) ui_slider_set(MPL.seek, (int)(p / 1000));
    if (st == PM_ENDED) {
        if (MPL.cur + 1 < MPL.nfiles && !MPL.video) pl_play(MPL.cur + 1);     /* on to the next song */
        else pl_set_play_label(false);
    }
}
static void pl_closed(wm_win_t *w)
{
    (void)w;
    plat_media_close();
    if (MPL.tick) lv_timer_delete(MPL.tick);
    memset(&MPL, 0, sizeof MPL);
}
static void player_open(const char *arg)
{
    if (!MPL.w) {
        wm_win_cfg_t c = { .title = "Media Player", .x = -1, .w = 600, .h = 380, .resizable = true, .app_name = "Media Player", .on_close = pl_closed };
        MPL.w = wm_window(&c);
        MPL.cur = -1;
        lv_obj_t *root = lv_obj_create(wm_content(MPL.w));
        lv_obj_remove_style_all(root);
        lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
        ui_flex(root, LV_FLEX_FLOW_ROW, 10, 10);
        /* left: the picture (or the movie), the title, the controls */
        lv_obj_t *left = lv_obj_create(root);
        lv_obj_remove_style_all(left);
        lv_obj_set_size(left, 1, LV_PCT(100));                    /* the width comes from flex_grow */
        lv_obj_set_flex_grow(left, 1);
        ui_flex(left, LV_FLEX_FLOW_COLUMN, 6, 0);
        MPL.stage = lv_obj_create(left);
        lv_obj_remove_style_all(MPL.stage);
        lv_obj_set_width(MPL.stage, LV_PCT(100));
        lv_obj_set_flex_grow(MPL.stage, 1);
        lv_obj_set_style_bg_color(MPL.stage, lv_color_hex(0x1c1c22), 0);
        lv_obj_set_style_bg_opa(MPL.stage, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(MPL.stage, lv_color_hex(C_INK), 0);
        lv_obj_set_style_border_width(MPL.stage, ui_hair(), 0);
        lv_obj_remove_flag(MPL.stage, LV_OBJ_FLAG_SCROLLABLE);
        MPL.art = wm_icon(MPL.stage, "speaker", 64);
        lv_obj_center(MPL.art);
        MPL.title = ui_label(left, "", T5F_UI, C_INK);
        lv_label_set_long_mode(MPL.title, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_width(MPL.title, LV_PCT(100));
        MPL.info = ui_label(left, "", T5F_META, C_INK2);
        lv_obj_t *sr = mrow(left, 6);
        MPL.pos = ui_label(sr, "0:00", T5F_META, C_INK2);
        MPL.seek = ui_slider(sr, 230, 0, 1, 0, 11, true, NULL, NULL);      /* pointed thumb, ticks every tenth */
        lv_obj_set_flex_grow(MPL.seek, 1);
        lv_obj_add_event_cb(MPL.seek, on_seek_press, LV_EVENT_PRESSED, NULL);
        lv_obj_add_event_cb(MPL.seek, on_seek_release, LV_EVENT_RELEASED, NULL);
        MPL.dur = ui_label(sr, "0:00", T5F_META, C_INK2);
        lv_obj_t *tr = mrow(left, 8);
        ui_button(tr, "Previous", false, on_prev, NULL);
        MPL.play = ui_button(tr, "Play", true, on_play, NULL);
        ui_button(tr, "Next", false, on_next, NULL);
        lv_obj_t *sp = lv_obj_create(tr);
        lv_obj_remove_style_all(sp);
        lv_obj_set_flex_grow(sp, 1);
        wm_icon(tr, "speaker", 12);
        ui_slider(tr, 90, 0, 100, plat_setting_get("mvol", 100), 5, true, on_mvol, NULL);
        /* right: what's in the folder */
        lv_obj_t *g = ui_group(root, "Playlist", false);           /* the group's body; its frame is the parent */
        lv_obj_set_size(lv_obj_get_parent(g), PT(190), LV_PCT(100));
        lv_obj_set_height(g, LV_PCT(100));
        MPL.list = ui_scrollview(g, false);
        ui_flex(MPL.list, LV_FLEX_FLOW_COLUMN, 1, 2);
        MPL.tick = lv_timer_create(pl_tick, 250, NULL);
    } else wm_focus(MPL.w);
    /* arg: a file to play (its folder becomes the list), or nothing: the Music folder */
    char dir[160] = "/sd/Music", file[64] = "";
    if (arg && arg[0]) {
        snprintf(dir, sizeof dir, "%s", arg);
        char *sl = strrchr(dir, '/');
        if (sl) { snprintf(file, sizeof file, "%s", sl + 1); *sl = 0; }
    } else if (!plat_volume_present("/sd")) snprintf(dir, sizeof dir, "/data");
    pl_load_dir(dir);
    pl_build_list();
    for (int i = 0; i < MPL.nfiles; i++) if (!strcmp(MPL.files[i], file)) { pl_play(i); break; }
}
static const app_t PLAYER = { "player", "Media Player", "media", player_open, true };

/* ---- Sound Recorder --------------------------------------------------------------------------------- */
static PSRAM_BSS struct {
    wm_win_t *w;
    lv_obj_t *time, *state, *level, *quality, *rec, *stop, *last_btn;
    lv_timer_t *tick;
    char last[160];
} SR;
static const int RATES[] = { 16000, 32000, 48000 };

static void sr_paint(void)
{
    uint32_t ms;
    int peak;
    uint64_t bytes;
    bool on = plat_srec_status(&ms, &peak, &bytes);
    char b[96];
    mmss(ms, b, sizeof b);
    lv_label_set_text(SR.time, b);
    if (on) snprintf(b, sizeof b, "Recording \xc2\xb7 %.1f MB", bytes / 1048576.0);
    else snprintf(b, sizeof b, "%s", SR.last[0] ? strrchr(SR.last, '/') + 1 : "Ready");
    lv_label_set_text(SR.state, b);
    ui_usage_set(SR.level, on ? LV_CLAMP(0, (peak + 60) * 1000 / 60, 1000) : 0, 0);    /* -60..0 dBFS */
    if (on) { lv_obj_add_state(SR.rec, LV_STATE_DISABLED); lv_obj_remove_state(SR.stop, LV_STATE_DISABLED); }
    else { lv_obj_remove_state(SR.rec, LV_STATE_DISABLED); lv_obj_add_state(SR.stop, LV_STATE_DISABLED); }
    if (SR.last[0] && !on) lv_obj_remove_state(SR.last_btn, LV_STATE_DISABLED); else lv_obj_add_state(SR.last_btn, LV_STATE_DISABLED);
}
static void sr_tick(lv_timer_t *t) { (void)t; sr_paint(); }
static void on_record(lv_event_t *e)
{
    (void)e;
    int y, mo, d, h, mi;
    char name[96];
    if (plat_time_local(&y, &mo, &d, &h, &mi)) snprintf(name, sizeof name, "Recording %04d-%02d-%02d %02d%02d", y, mo, d, h, mi);
    else snprintf(name, sizeof name, "Recording %u", (unsigned)(plat_ms() / 1000));
    const char *vol = plat_volume_present("/sd") ? "/sd" : "/data";
    char err[96];
    snprintf(SR.last, sizeof SR.last, "%s/Recordings/%s.wav", vol, name);
    int q = ui_popup_get(SR.quality);
    plat_setting_set("srec_q", q);
    if (!plat_srec_start(SR.last, RATES[LV_CLAMP(0, q, 2)], err, sizeof err)) {
        SR.last[0] = 0;
        wm_alert_kind(WM_STOP, "The recording didn't start.", err, OK1, 1, 0, NULL, NULL);
    } else plat_sound("click");
    sr_paint();
}
static void on_srstop(lv_event_t *e) { (void)e; plat_srec_stop(); sr_paint(); }
static void on_play_last(lv_event_t *e) { (void)e; if (SR.last[0]) app_open("player", SR.last); }
static void on_folder(lv_event_t *e) { (void)e; char d[96]; snprintf(d, sizeof d, "%s/Recordings", plat_volume_present("/sd") ? "/sd" : "/data"); app_open("files", d); }
static void on_gain(lv_event_t *e) { plat_set_mic_gain(ui_slider_get(lv_event_get_current_target_obj(e))); }
static void sr_closed(wm_win_t *w)
{
    (void)w;
    plat_srec_stop();
    if (SR.tick) lv_timer_delete(SR.tick);
    memset(&SR, 0, sizeof SR);
}
static void srec_open(const char *arg)
{
    (void)arg;
    if (SR.w) { wm_focus(SR.w); return; }
    wm_win_cfg_t c = { .title = "Sound Recorder", .x = -1, .w = 400, .h = 260, .app_name = "Sound Recorder", .on_close = sr_closed };
    SR.w = wm_window(&c);
    lv_obj_t *col = lv_obj_create(wm_content(SR.w));
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(col, LV_FLEX_FLOW_COLUMN, 8, 12);
    lv_obj_t *top = mrow(col, 12);
    wm_icon(top, "sound", 32);
    lv_obj_t *tc = lv_obj_create(top);
    lv_obj_remove_style_all(tc);
    lv_obj_set_size(tc, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    ui_flex(tc, LV_FLEX_FLOW_COLUMN, 2, 0);
    SR.time = ui_label(tc, "0:00", T5F_HERO, C_INK);
    SR.state = ui_label(tc, "Ready", T5F_META, C_INK2);
    lv_obj_t *g = ui_group(col, "Input level", false);
    lv_obj_t *lr = mrow(g, 8);
    SR.level = ui_usage(lr, 250);
    lv_obj_t *gr = mrow(g, 8);
    ui_label(gr, "Microphone gain:", T5F_BODY, C_INK);
    ui_slider(gr, 140, 0, 37, plat_mic_gain(), 0, true, on_gain, NULL);
    wm_item_t qi[3];
    memset(qi, 0, sizeof qi);
    qi[0].label = "Voice (16 kHz)";
    qi[1].label = "Standard (32 kHz)";
    qi[2].label = "High (48 kHz)";
    lv_obj_t *slot = ui_labeled(col, "Quality:", 60);
    SR.quality = ui_popup(slot, qi, 3, plat_setting_get("srec_q", 1), 170, NULL, NULL);
    lv_obj_t *br = mrow(col, 10);
    lv_obj_set_flex_align(br, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    ui_button(br, "Open Folder", false, on_folder, NULL);
    SR.last_btn = ui_button(br, "Play", false, on_play_last, NULL);
    SR.stop = ui_button(br, "Stop", false, on_srstop, NULL);
    SR.rec = ui_button(br, "Record", true, on_record, NULL);
    SR.tick = lv_timer_create(sr_tick, 100, NULL);
    sr_paint();
    wm_fit_height(SR.w);
}
static const app_t SREC = { "srec", "Sound Recorder", "sound", srec_open, true };

void app_media_register(void) { app_register(&PLAYER); app_register(&SREC); }
