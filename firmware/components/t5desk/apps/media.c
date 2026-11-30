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
#define PL_KIND_PT 66                     /* the Kind column's width */
static PSRAM_BSS struct {
    wm_win_t *w;
    lv_obj_t *stage, *art, *title, *info, *pos, *dur, *seek, *play, *list, *folder;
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
        if (lv_obj_get_child_count(r) < 2) continue;               /* the "no files" note */
        bool on = (int)i == MPL.cur;                               /* the one playing: highlighted, black on lavender */
        lv_obj_set_style_bg_color(lv_obj_get_child(r, 0), lv_color_hex(on ? C_THUMB : 0xe8e8e8), 0);
        lv_obj_set_style_bg_color(lv_obj_get_child(r, 1), lv_color_hex(on ? C_THUMB : C_HI), 0);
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
    const char *fs = strrchr(MPL.dir, '/');
    lv_label_set_text(MPL.folder, fs && fs[1] ? fs + 1 : MPL.dir);
    for (int i = 0; i < MPL.nfiles; i++) {
        lv_obj_t *r = mrow(MPL.list, 0);                          /* the row: name cell (shaded: sorted), kind cell */
        lv_obj_set_size(r, LV_PCT(100), PT(19));
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(r, pl_row_click, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        const char *d = strrchr(MPL.files[i], '.');
        bool movie = d && !strcasecmp(d, ".avi");
        lv_obj_t *nc = mrow(r, 4);
        lv_obj_set_height(nc, LV_PCT(100));
        lv_obj_set_flex_grow(nc, 1);
        lv_obj_set_style_pad_left(nc, PT(4), 0);
        lv_obj_set_style_bg_opa(nc, LV_OPA_COVER, 0);
        lv_obj_remove_flag(nc, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(nc, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_t *ic = wm_icon(nc, movie ? "media" : "speaker", 16);
        lv_obj_remove_flag(ic, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t *l = ui_label(nc, MPL.files[i], T5F_BODY, C_INK);
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_width(l, 1);                                   /* the width comes from flex_grow: one line, cut with ... */
        lv_obj_set_flex_grow(l, 1);
        lv_obj_t *k = ui_label(r, movie ? "movie" : d && !strcasecmp(d, ".mp3") ? "MP3 sound" : "WAV sound", T5F_META, C_INK);
        lv_obj_set_size(k, PT(PL_KIND_PT), LV_PCT(100));
        lv_label_set_long_mode(k, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_pad_left(k, PT(6), 0);
        lv_obj_set_style_pad_top(k, PT(3), 0);
        lv_obj_set_style_bg_opa(k, LV_OPA_COVER, 0);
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
static void player_open(const char *arg);
static const char *const MEDIA_EXTS[] = { "wav", "mp3", "avi", NULL };
static void pl_chosen(const char *path, void *arg) { (void)arg; player_open(path); }
static void pl_open_dlg(void *a) { (void)a; ui_open_dialog("Open Music or a Movie", "Media Player", "/sd/Music", MEDIA_EXTS, pl_chosen, NULL); }
static void pl_close(void *a) { (void)a; if (MPL.w) wm_close(MPL.w); }
static void pl_key(wm_win_t *w, uint32_t key, uint8_t mods) { (void)w; (void)mods; if (key == 'o' || key == 'O') pl_open_dlg(NULL); }
static const wm_item_t PL_FILE[] = { { .label = "Open...", .shortcut = "Ctrl O", .fn = pl_open_dlg }, { 0 },
                                     { .label = "Close Window", .shortcut = "Ctrl W", .fn = pl_close } };
static const wm_menu_t PL_MENU = { "File", PL_FILE, 3 };
static void player_open(const char *arg)
{
    if (!MPL.w) {
        wm_win_cfg_t c = { .title = "Media Player", .x = -1, .w = 600, .h = 380, .resizable = true, .app_name = "Media Player", .on_close = pl_closed,
                           .menus = &PL_MENU, .menu_count = 1, .on_key = pl_key };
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
        /* a list view, as the Finder draws one: the folder's name, column headings (the sorted one
         * darker), and rows with the sorted column shaded */
        lv_obj_t *side = lv_obj_create(root);
        lv_obj_remove_style_all(side);
        lv_obj_set_size(side, PT(196), LV_PCT(100));
        ui_flex(side, LV_FLEX_FLOW_COLUMN, 3, 0);
        MPL.folder = ui_label(side, "", T5F_UI, C_INK);
        lv_label_set_long_mode(MPL.folder, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_width(MPL.folder, LV_PCT(100));
        lv_obj_t *box = lv_obj_create(side);
        lv_obj_remove_style_all(box);
        lv_obj_set_width(box, LV_PCT(100));
        lv_obj_set_flex_grow(box, 1);
        lv_obj_set_style_border_color(box, lv_color_hex(C_INK), 0);
        lv_obj_set_style_border_width(box, ui_hair(), 0);
        lv_obj_set_style_pad_all(box, ui_hair(), 0);
        lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
        ui_flex(box, LV_FLEX_FLOW_COLUMN, 0, 0);
        lv_obj_set_style_pad_all(box, ui_hair(), 0);
        lv_obj_t *hdr = lv_obj_create(box);
        lv_obj_remove_style_all(hdr);
        lv_obj_set_size(hdr, LV_PCT(100), PT(17));
        ui_flex(hdr, LV_FLEX_FLOW_ROW, 0, 0);
        lv_obj_set_style_border_color(hdr, lv_color_hex(C_INK), 0);
        lv_obj_set_style_border_width(hdr, ui_hair(), 0);
        lv_obj_set_style_border_side(hdr, LV_BORDER_SIDE_BOTTOM, 0);
        for (int c = 0; c < 2; c++) {
            lv_obj_t *h = lv_obj_create(hdr);
            lv_obj_remove_style_all(h);
            lv_obj_set_height(h, LV_PCT(100));
            if (c == 0) lv_obj_set_flex_grow(h, 1); else lv_obj_set_width(h, PT(PL_KIND_PT));
            lv_obj_set_style_bg_color(h, lv_color_hex(c == 0 ? 0xa8a8a8 : C_FACE), 0);   /* sorted by name */
            lv_obj_set_style_bg_opa(h, LV_OPA_COVER, 0);
            lv_obj_set_style_border_color(h, lv_color_hex(C_SH), 0);
            lv_obj_set_style_border_width(h, ui_hair(), 0);
            lv_obj_set_style_border_side(h, LV_BORDER_SIDE_RIGHT, 0);
            ui_bevel(h, false);
            lv_obj_t *l = ui_label(h, c == 0 ? "Name" : "Kind", T5F_BODY, C_INK);
            lv_obj_align(l, c == 0 ? LV_ALIGN_CENTER : LV_ALIGN_LEFT_MID, c == 0 ? 0 : PT(6), 0);
        }
        lv_obj_t *corner = ui_box(hdr, 0, 0, 16, -1, C_FACE);     /* above the scroll bar, with the sort direction */
        lv_obj_set_height(corner, LV_PCT(100));
        ui_bevel(corner, false);
        lv_obj_center(ui_glyph(corner, UI_GLYPH_UP, 8, 6));
        MPL.list = ui_scrollview(box, false);
        lv_obj_set_width(MPL.list, LV_PCT(100));
        lv_obj_set_flex_grow(MPL.list, 1);
        lv_obj_set_style_bg_color(MPL.list, lv_color_hex(C_HI), 0);
        lv_obj_set_style_bg_opa(MPL.list, LV_OPA_COVER, 0);
        ui_flex(MPL.list, LV_FLEX_FLOW_COLUMN, 0, 0);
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
