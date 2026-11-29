// The simulator's media (plat.h): no sound card, so playback is a clock that runs at the file's
// pace (WAV durations are read from the header; MP3s pretend to be 3 minutes), a movie is a gray
// rectangle with a frame counter, and recording writes a real WAV of a quiet test tone.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "lvgl.h"
#include "t5desk/plat.h"

uint32_t sim_ms(void);
static struct { int state; uint32_t dur, base_pos, base_t; lv_obj_t *vid, *lab; bool video; int fps; } P;
static int s_gain = 24;

static uint32_t pos_now(void)
{
    uint32_t p = P.base_pos + (P.state == PM_PLAYING ? sim_ms() - P.base_t : 0);
    if (p >= P.dur) { p = P.dur; if (P.state == PM_PLAYING) P.state = PM_ENDED; }
    return p;
}
static void vid_tick(lv_timer_t *t)
{
    if (!P.vid || !lv_obj_is_valid(P.vid)) { lv_timer_delete(t); return; }
    char b[48];
    snprintf(b, sizeof b, "movie frame %u", (unsigned)(pos_now() * (uint32_t)P.fps / 1000));
    lv_label_set_text(P.lab, b);
}
bool plat_media_open(const char *path, lv_obj_t *parent, plat_media_info_t *info, char *err, size_t n)
{
    plat_media_close();
    memset(info, 0, sizeof *info);
    char real[220];
    plat_path(path, real, sizeof real);
    FILE *f = fopen(real, "rb");
    if (!f) { snprintf(err, n, "The file couldn't be opened."); return false; }
    uint8_t h[44] = { 0 };
    size_t got = fread(h, 1, 44, f);
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fclose(f);
    size_t pl = strlen(real);
    P.video = pl > 4 && !strcasecmp(real + pl - 4, ".avi");
    if (P.video) {
        info->video = true; info->w = 1280; info->h = 720; info->fps = P.fps = 30;
        P.dur = info->duration_ms = 12000;
        P.vid = lv_obj_create(parent);
        lv_obj_remove_style_all(P.vid);
        lv_obj_set_size(P.vid, LV_PCT(90), LV_PCT(90));
        lv_obj_set_style_bg_color(P.vid, lv_color_hex(0x30343c), 0);
        lv_obj_set_style_bg_opa(P.vid, LV_OPA_COVER, 0);
        lv_obj_center(P.vid);
        P.lab = lv_label_create(P.vid);
        lv_obj_set_style_text_color(P.lab, lv_color_hex(0xffffff), 0);
        lv_obj_center(P.lab);
        lv_timer_create(vid_tick, 100, NULL);
    } else if (got == 44 && !memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVE", 4)) {
        uint32_t rate = h[24] | h[25] << 8 | h[26] << 16 | (uint32_t)h[27] << 24;
        uint32_t bps = h[28] | h[29] << 8 | h[30] << 16 | (uint32_t)h[31] << 24;
        info->rate = rate; info->channels = h[22];
        P.dur = info->duration_ms = bps ? (uint32_t)((uint64_t)(len - 44) * 1000 / bps) : 0;
    } else if (pl > 4 && !strcasecmp(real + pl - 4, ".mp3")) {
        info->rate = 44100; info->channels = 2;
        P.dur = info->duration_ms = 180000;
    } else { snprintf(err, n, "It isn't a sound file Bench OS knows."); return false; }
    P.state = PM_PLAYING;
    P.base_pos = 0;
    P.base_t = sim_ms();
    return true;
}
void plat_media_pause(bool paused)
{
    if (P.state != PM_PLAYING && P.state != PM_PAUSED) return;
    P.base_pos = pos_now();
    P.base_t = sim_ms();
    P.state = paused ? PM_PAUSED : PM_PLAYING;
}
void plat_media_seek(uint32_t ms) { P.base_pos = ms < P.dur ? ms : P.dur; P.base_t = sim_ms(); if (P.state == PM_ENDED) P.state = PM_PLAYING; }
int plat_media_state(uint32_t *pos_ms) { uint32_t p = P.state ? pos_now() : 0; if (pos_ms) *pos_ms = p; return P.state; }
void plat_media_volume(int pct) { (void)pct; }
void plat_media_close(void)
{
    if (P.vid && lv_obj_is_valid(P.vid)) lv_obj_delete(P.vid);
    memset(&P, 0, sizeof P);
}
bool plat_headphones(void) { return false; }

static struct { bool on; FILE *f; int rate; uint32_t t0; uint64_t bytes; } R;
static void wav_header(uint8_t h[44], int rate, uint32_t data)
{
    uint32_t v;
    uint16_t s;
    memcpy(h, "RIFF", 4); v = 36 + data; memcpy(h + 4, &v, 4); memcpy(h + 8, "WAVEfmt ", 8);
    v = 16; memcpy(h + 16, &v, 4); s = 1; memcpy(h + 20, &s, 2); memcpy(h + 22, &s, 2);
    v = (uint32_t)rate; memcpy(h + 24, &v, 4); v = (uint32_t)rate * 2; memcpy(h + 28, &v, 4);
    s = 2; memcpy(h + 32, &s, 2); s = 16; memcpy(h + 34, &s, 2); memcpy(h + 36, "data", 4); memcpy(h + 40, &data, 4);
}
bool plat_srec_start(const char *path, int rate, char *err, size_t n)
{
    char real[220], dir[220];
    plat_path(path, real, sizeof real);
    snprintf(dir, sizeof dir, "%s", real);
    char *sl = strrchr(dir, '/');
    if (sl) { *sl = 0; plat_mkdir(dir); }
    R.f = fopen(real, "wb");
    if (!R.f) { snprintf(err, n, "The recording couldn't be saved there."); return false; }
    uint8_t h[44];
    wav_header(h, rate, 0);
    fwrite(h, 1, 44, R.f);
    R.rate = rate; R.t0 = sim_ms(); R.bytes = 0; R.on = true;
    return true;
}
static void srec_fill(void)                      /* the samples the clock says have arrived: a soft 440 Hz tone */
{
    uint64_t want = (uint64_t)(sim_ms() - R.t0) * (uint64_t)R.rate / 1000 * 2;
    while (R.bytes < want) {
        int16_t s = (int16_t)(2000 * sin(2 * M_PI * 440 * (double)(R.bytes / 2) / R.rate));
        fwrite(&s, 2, 1, R.f);
        R.bytes += 2;
    }
}
void plat_srec_stop(void)
{
    if (!R.on) return;
    srec_fill();
    uint8_t h[44];
    wav_header(h, R.rate, (uint32_t)R.bytes);
    fseek(R.f, 0, SEEK_SET);
    fwrite(h, 1, 44, R.f);
    fclose(R.f);
    R.on = false;
}
bool plat_srec_status(uint32_t *ms, int *peak, uint64_t *bytes)
{
    if (R.on) srec_fill();
    if (ms) *ms = R.on ? sim_ms() - R.t0 : 0;
    if (peak) *peak = R.on ? -18 + (int)(6 * sin(sim_ms() / 300.0)) : -90;
    if (bytes) *bytes = R.bytes;
    return R.on;
}
int plat_mic_gain(void) { return s_gain; }
void plat_set_mic_gain(int db) { s_gain = db; }
