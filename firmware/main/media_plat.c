// Media on the device (plat.h): sound files through t5_audio's player (WAV, MP3), Motion-JPEG
// AVI video through the hardware JPEG decoder onto a video plane, and WAV sound recording.
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "t5_audio/audio.h"
#include "t5_audio/decode.h"
#include "t5_audio/dsp.h"
#include "t5_camera/camera.h"
#include "t5_core/plane.h"
#include "t5_ui/plane.h"
#include "t5desk/plat.h"

/* ---- sound files -------------------------------------------------------------------------------- */
static t5_audio_player_t *s_player;
static int s_vol = 100;

/* ---- AVI video ----------------------------------------------------------------------------------- */
#define VBUFS 3
typedef struct { uint32_t off, len; } vframe_t;
static struct {
    FILE *f;
    vframe_t *fr;
    int nfr, fps, w, h, pw, ph;            /* picture, and its 16-aligned decode size */
    uint8_t *jpeg;
    size_t jpeg_cap;
    uint16_t *buf[VBUFS];
    uint32_t seq[VBUFS];
    size_t buf_bytes;
    t5_plane_t *plane;
    lv_obj_t *obj;
    int k;
    TaskHandle_t task;
    SemaphoreHandle_t gone;
    volatile bool stop, paused;
    volatile int seek_frame;                /* -1 none */
    volatile int frame;                     /* the one showing */
    volatile int state;
} V;

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

/* The frame list: from idx1 when there is one, else by walking movi. */
static bool avi_parse(FILE *f, char *err, size_t n)
{
    uint8_t h[12];
    if (fread(h, 1, 12, f) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "AVI ", 4)) { snprintf(err, n, "It isn't an AVI movie."); return false; }
    uint32_t movi = 0, movi_end = 0, idx = 0, idx_len = 0, us_per_frame = 0;
    long pos = 12;
    for (;;) {
        uint8_t c[12];
        if (fseek(f, pos, SEEK_SET) || fread(c, 1, 8, f) != 8) break;
        uint32_t len = rd32(c + 4);
        if (!memcmp(c, "LIST", 4)) {
            if (fread(c + 8, 1, 4, f) != 4) break;
            if (!memcmp(c + 8, "hdrl", 4)) {
                uint8_t ah[64];
                if (fread(ah, 1, 8 + 56, f) == 64 && !memcmp(ah, "avih", 4)) {
                    us_per_frame = rd32(ah + 8);
                    V.w = (int)rd32(ah + 8 + 32);
                    V.h = (int)rd32(ah + 8 + 36);
                }
            } else if (!memcmp(c + 8, "movi", 4)) { movi = (uint32_t)pos + 8; movi_end = (uint32_t)pos + 8 + len; }
        } else if (!memcmp(c, "idx1", 4)) { idx = (uint32_t)pos + 8; idx_len = len; }
        pos += 8 + len + (len & 1);
    }
    if (!movi) { snprintf(err, n, "The movie has no pictures in it."); return false; }
    V.fps = us_per_frame ? (int)((1000000 + us_per_frame / 2) / us_per_frame) : 30;
    if (V.fps < 1 || V.fps > 120) V.fps = 30;
    int cap = idx_len ? (int)(idx_len / 16) : 20000;
    V.fr = heap_caps_malloc(sizeof(vframe_t) * (size_t)cap, MALLOC_CAP_SPIRAM);
    if (!V.fr) { snprintf(err, n, "Not enough memory for the movie's index."); return false; }
    V.nfr = 0;
    if (idx_len) {
        uint8_t e[16];
        fseek(f, (long)idx, SEEK_SET);
        for (int i = 0; i < cap && fread(e, 1, 16, f) == 16; i++)
            if (!memcmp(e + 2, "dc", 2) && rd32(e + 12)) V.fr[V.nfr++] = (vframe_t){ movi + rd32(e + 8) + 8, rd32(e + 12) };
        /* some writers count from the file's start, not from movi */
        if (V.nfr && V.fr[0].off - 8 >= movi_end) for (int i = 0; i < V.nfr; i++) V.fr[i].off -= movi;
    } else {
        for (long p = (long)movi + 4; V.nfr < cap && p + 8 <= (long)movi_end;) {
            uint8_t c[8];
            if (fseek(f, p, SEEK_SET) || fread(c, 1, 8, f) != 8) break;
            uint32_t len = rd32(c + 4);
            if (!memcmp(c + 2, "dc", 2) && len) V.fr[V.nfr++] = (vframe_t){ (uint32_t)p + 8, len };
            p += 8 + len + (len & 1);
        }
    }
    if (!V.nfr) { snprintf(err, n, "The movie has no pictures in it."); return false; }
    return true;
}
static void video_task(void *arg)
{
    (void)arg;
    int64_t t0 = esp_timer_get_time();
    int first = 0, nb = 0;
    while (!V.stop) {
        if (V.seek_frame >= 0) { first = V.frame = V.seek_frame; V.seek_frame = -1; t0 = esp_timer_get_time(); if (V.state == PM_ENDED) V.state = PM_PLAYING; }
        if (V.paused) { vTaskDelay(pdMS_TO_TICKS(20)); t0 = esp_timer_get_time() - (int64_t)(V.frame - first) * 1000000 / V.fps; continue; }
        if (V.frame >= V.nfr) { V.state = PM_ENDED; vTaskDelay(pdMS_TO_TICKS(50)); continue; }
        const vframe_t *fr = &V.fr[V.frame];
        if (fr->len > V.jpeg_cap) {
            heap_caps_free(V.jpeg);
            V.jpeg_cap = (fr->len + 4095) & ~4095u;
            V.jpeg = t5_jpeg_alloc(V.jpeg_cap);
            if (!V.jpeg) { V.jpeg_cap = 0; V.state = PM_ERROR; break; }
        }
        if (fseek(V.f, (long)fr->off, SEEK_SET) || fread(V.jpeg, 1, fr->len, V.f) != fr->len) { V.state = PM_ERROR; break; }
        int b = nb;
        for (int tries = 0; V.seq[b] && !t5_plane_released(V.plane, V.seq[b]) && tries < 100 && !V.stop; tries++) vTaskDelay(pdMS_TO_TICKS(5));
        uint16_t w, h;
        if (t5_jpeg_decode_dma(V.jpeg, fr->len, V.buf[b], V.buf_bytes, &w, &h) == T5_OK) {
            int64_t due = t0 + (int64_t)(V.frame - first) * 1000000 / V.fps;
            int64_t wait = due - esp_timer_get_time();
            if (wait > 1000) vTaskDelay(pdMS_TO_TICKS(wait / 1000));
            for (int tries = 0; !t5_plane_ready(V.plane) && tries < 50 && !V.stop; tries++) vTaskDelay(pdMS_TO_TICKS(2));
            if (t5_plane_closed(V.plane)) break;
            t5_plane_src_t src = { .buf = V.buf[b], .fmt = T5_PLANE_RGB565, .pic_w = (uint16_t)V.pw, .pic_h = (uint16_t)V.ph,
                                   .w = (uint16_t)V.w, .h = (uint16_t)V.h, .k = (uint16_t)V.k };
            V.seq[b] = t5_plane_post(V.plane, &src);
            nb = (nb + 1) % VBUFS;
        }
        V.frame++;
    }
    xSemaphoreGive(V.gone);
    vTaskDeleteWithCaps(NULL);           /* its stack came from PSRAM */
}
static void video_close(void)
{
    if (V.task) {
        V.stop = true;
        xSemaphoreTake(V.gone, pdMS_TO_TICKS(2000));
        V.task = NULL;
    }
    if (V.obj && lv_obj_is_valid(V.obj)) lv_obj_delete(V.obj);       /* lets go of the plane */
    V.obj = NULL;
    if (V.plane) { t5_plane_release(V.plane); V.plane = NULL; }
    for (int i = 0; i < VBUFS; i++) { heap_caps_free(V.buf[i]); V.buf[i] = NULL; V.seq[i] = 0; }
    heap_caps_free(V.jpeg); V.jpeg = NULL; V.jpeg_cap = 0;
    heap_caps_free(V.fr); V.fr = NULL;
    if (V.f) { fclose(V.f); V.f = NULL; }
    if (V.gone) { vSemaphoreDelete(V.gone); V.gone = NULL; }
    V.state = PM_NONE;
}
static bool video_open(const char *path, lv_obj_t *parent, plat_media_info_t *info, char *err, size_t n)
{
    memset(&V, 0, sizeof V);
    V.seek_frame = -1;
    V.f = fopen(path, "rb");
    if (!V.f) { snprintf(err, n, "The file couldn't be opened."); return false; }
    setvbuf(V.f, NULL, _IOFBF, 16384);
    if (!avi_parse(V.f, err, n)) { video_close(); return false; }
    /* the real size, and the decoder's 16-aligned one, from the first frame */
    uint8_t *j = heap_caps_malloc(V.fr[0].len, MALLOC_CAP_SPIRAM);
    uint16_t pw = 0, ph = 0, w = 0, h = 0;
    bool ok = j && !fseek(V.f, (long)V.fr[0].off, SEEK_SET) && fread(j, 1, V.fr[0].len, V.f) == V.fr[0].len &&
              t5_jpeg_size(j, V.fr[0].len, &pw, &ph) == T5_OK && t5_jpeg_dims(j, V.fr[0].len, &w, &h) == T5_OK;
    heap_caps_free(j);
    if (!ok) { snprintf(err, n, "The pictures aren't Motion JPEG."); video_close(); return false; }
    V.w = w; V.h = h; V.pw = pw; V.ph = ph;
    V.buf_bytes = ((size_t)pw * ph * 2 + 4095) & ~4095u;
    for (int i = 0; i < VBUFS; i++) if (!(V.buf[i] = t5_jpeg_alloc(V.buf_bytes))) { snprintf(err, n, "Not enough memory to play the movie."); video_close(); return false; }
    lv_obj_update_layout(parent);
    int aw = lv_obj_get_content_width(parent), ah = lv_obj_get_content_height(parent);
    V.k = LV_MIN(16 * aw / V.w, 16 * ah / V.h);
    V.k = LV_CLAMP(1, V.k, 64);
    t5_plane_src_t probe = { .pic_w = (uint16_t)pw, .pic_h = (uint16_t)ph, .w = (uint16_t)w, .h = (uint16_t)h, .k = (uint16_t)V.k };
    int ow, oh;
    t5_plane_src_out(&probe, &ow, &oh);
    V.plane = t5_plane_new(ow, oh);
    if (!V.plane) { snprintf(err, n, "The screen couldn't show the movie."); video_close(); return false; }
    V.obj = t5_ui_plane_create(parent, V.plane);
    lv_obj_center(V.obj);
    V.gone = xSemaphoreCreateBinary();
    V.state = PM_PLAYING;
    if (xTaskCreatePinnedToCoreWithCaps(video_task, "video", 6144, NULL, 5, &V.task, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        V.task = NULL;
        snprintf(err, n, "The movie couldn't start.");
        video_close();
        return false;
    }
    info->video = true;
    info->w = w; info->h = h; info->fps = V.fps;
    info->duration_ms = (uint32_t)((uint64_t)V.nfr * 1000 / (uint32_t)V.fps);
    return true;
}

typedef struct { const char *path; plat_media_info_t *info; char *err; size_t n; bool ok; SemaphoreHandle_t done; } open_job_t;
static void open_task(void *arg)
{
    open_job_t *j = arg;
    t5_audio_dec_t *d;
    t5_err_t e = t5_audio_dec_open(j->path, &d);
    if (e != T5_OK) {
        snprintf(j->err, j->n, e == T5_ERR_NOT_SUPPORTED ? "This kind of sound file can't be played." : e == T5_ERR_NOT_FOUND ? "The file couldn't be opened." : "It isn't a sound file Bench OS knows, or it's damaged.");
    } else {
        t5_audio_info_t ai;
        t5_audio_dec_info(d, &ai);
        t5_audio_dec_close(d);
        j->info->duration_ms = ai.duration_ms;
        j->info->rate = ai.rate;
        j->info->channels = ai.channels;
        e = t5_audio_play_file(j->path, T5_AUDIO_USAGE_MEDIA, &s_player);
        if (e != T5_OK) { s_player = NULL; snprintf(j->err, j->n, e == T5_ERR_BUSY ? "Too many sounds are playing." : "The sound couldn't start."); }
        else { t5_audio_player_set_volume(s_player, s_vol); j->ok = true; }
    }
    xSemaphoreGive(j->done);
    vTaskDeleteWithCaps(NULL);           /* its stack came from PSRAM */
}
static bool is_avi(const char *p) { size_t n = strlen(p); return n > 4 && !strcasecmp(p + n - 4, ".avi"); }

bool plat_media_open(const char *path, lv_obj_t *video_parent, plat_media_info_t *info, char *err, size_t n)
{
    plat_media_close();
    memset(info, 0, sizeof *info);
    char real[220];
    plat_path(path, real, sizeof real);
    if (is_avi(real)) {
        if (!video_parent) { snprintf(err, n, "There's nowhere to show the movie."); return false; }
        return video_open(real, video_parent, info, err, n);
    }
    /* Opening an MP3 decodes its first frame, and minimp3 keeps ~16 KB of scratch on the stack:
     * more than the UI task has, so the open (and the player's) happens on a worker of its own. */
    open_job_t j = { .path = real, .info = info, .err = err, .n = n, .done = xSemaphoreCreateBinary() };
    if (!j.done || xTaskCreatePinnedToCoreWithCaps(open_task, "media.open", 24576, &j, 5, NULL, tskNO_AFFINITY,
                                                   MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        if (j.done) vSemaphoreDelete(j.done);
        snprintf(err, n, "Not enough memory to open the file.");
        return false;
    }
    xSemaphoreTake(j.done, portMAX_DELAY);
    vSemaphoreDelete(j.done);
    return j.ok;
}
void plat_media_pause(bool paused)
{
    if (s_player) t5_audio_player_pause(s_player, paused);
    if (V.task) V.paused = paused;
}
void plat_media_seek(uint32_t ms)
{
    if (s_player) t5_audio_player_seek(s_player, ms);
    if (V.task && V.nfr) V.seek_frame = LV_CLAMP(0, (int)((uint64_t)ms * (uint32_t)V.fps / 1000), V.nfr - 1);
}
int plat_media_state(uint32_t *pos_ms)
{
    if (pos_ms) *pos_ms = 0;
    if (s_player) {
        uint32_t p = 0;
        t5_audio_player_state_t st = t5_audio_player_state(s_player, &p);
        if (pos_ms) *pos_ms = p;
        return st == T5_AUDIO_PLAYER_PLAYING ? PM_PLAYING : st == T5_AUDIO_PLAYER_PAUSED ? PM_PAUSED : st == T5_AUDIO_PLAYER_ENDED ? PM_ENDED : PM_ERROR;
    }
    if (V.task) {
        if (pos_ms) *pos_ms = (uint32_t)((uint64_t)V.frame * 1000 / (uint32_t)V.fps);
        return V.state == PM_PLAYING && V.paused ? PM_PAUSED : V.state;
    }
    return PM_NONE;
}
void plat_media_volume(int pct) { s_vol = pct; if (s_player) t5_audio_player_set_volume(s_player, pct); }
void plat_media_close(void)
{
    if (s_player) { t5_audio_player_close(s_player); s_player = NULL; }
    if (V.task || V.f) video_close();
}
bool plat_headphones(void) { return t5_audio_headphones(); }

/* ---- sound recording ------------------------------------------------------------------------------- */
static struct {
    TaskHandle_t task;
    SemaphoreHandle_t gone;
    volatile bool stop, on;
    volatile uint32_t ms;
    volatile int peak;
    volatile uint64_t bytes;
    FILE *f;
    t5_audio_in_t *in;
    int rate;
} R;

static void wav_header(uint8_t h[44], int rate, uint32_t data)
{
    memcpy(h, "RIFF", 4);
    uint32_t v = 36 + data;
    memcpy(h + 4, &v, 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    v = 16; memcpy(h + 16, &v, 4);
    uint16_t s = 1; memcpy(h + 20, &s, 2);              /* PCM */
    s = 1; memcpy(h + 22, &s, 2);                       /* mono */
    v = (uint32_t)rate; memcpy(h + 24, &v, 4);
    v = (uint32_t)rate * 2; memcpy(h + 28, &v, 4);
    s = 2; memcpy(h + 32, &s, 2);
    s = 16; memcpy(h + 34, &s, 2);
    memcpy(h + 36, "data", 4);
    memcpy(h + 40, &data, 4);
}
static void srec_task(void *arg)
{
    (void)arg;
    size_t blk = (size_t)R.rate / 50 * 2;                   /* 20 ms */
    int16_t *pcm = heap_caps_malloc(blk, MALLOC_CAP_SPIRAM);
    while (pcm && !R.stop) {
        int n = t5_audio_in_read(R.in, pcm, blk, 200);
        if (n <= 0) continue;
        if (fwrite(pcm, 1, (size_t)n, R.f) != (size_t)n) break;      /* card full or pulled */
        R.bytes += (uint64_t)n;
        R.ms = (uint32_t)(R.bytes * 1000 / ((uint64_t)R.rate * 2));
        R.peak = t5_pcm_peak_dbfs(pcm, (size_t)n / 2);
    }
    heap_caps_free(pcm);
    xSemaphoreGive(R.gone);
    vTaskDeleteWithCaps(NULL);           /* its stack came from PSRAM */
}
bool plat_srec_start(const char *path, int rate, char *err, size_t n)
{
    if (R.on) { snprintf(err, n, "A recording is already going."); return false; }
    char real[220];
    plat_path(path, real, sizeof real);
    char dir[220];
    snprintf(dir, sizeof dir, "%s", real);
    char *sl = strrchr(dir, '/');
    if (sl) { *sl = 0; plat_mkdir(dir); }
    memset(&R, 0, sizeof R);
    R.rate = rate;
    R.f = fopen(real, "wb");
    if (!R.f) { snprintf(err, n, "The recording couldn't be saved there (is the microSD card in?)."); return false; }
    setvbuf(R.f, NULL, _IOFBF, 32768);
    uint8_t h[44];
    wav_header(h, rate, 0xffffffffu - 36);                 /* "streaming": fixed when it stops */
    fwrite(h, 1, 44, R.f);
    t5_audio_in_cfg_t c = { .rate = (uint32_t)rate, .channels = 1, .aec = false, .buffer_ms = 300 };
    if (t5_audio_in_open(&c, &R.in) != T5_OK) { fclose(R.f); R.f = NULL; snprintf(err, n, "The microphones couldn't start."); return false; }
    R.gone = xSemaphoreCreateBinary();
    if (xTaskCreatePinnedToCoreWithCaps(srec_task, "srec", 4096, NULL, 6, &R.task, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        t5_audio_in_close(R.in); fclose(R.f); R.f = NULL;
        snprintf(err, n, "The recording couldn't start.");
        return false;
    }
    R.on = true;
    return true;
}
void plat_srec_stop(void)
{
    if (!R.on) return;
    R.stop = true;
    xSemaphoreTake(R.gone, pdMS_TO_TICKS(2000));
    vSemaphoreDelete(R.gone);
    t5_audio_in_close(R.in);
    uint8_t h[44];
    wav_header(h, R.rate, (uint32_t)R.bytes);
    fseek(R.f, 0, SEEK_SET);
    fwrite(h, 1, 44, R.f);
    fclose(R.f);
    R.f = NULL;
    R.on = false;
}
bool plat_srec_status(uint32_t *ms, int *peak, uint64_t *bytes)
{
    if (ms) *ms = R.ms;
    if (peak) *peak = R.peak;
    if (bytes) *bytes = R.bytes;
    return R.on;
}
int plat_mic_gain(void) { return (int)(t5_audio_in_gain_db() + 0.5f); }
void plat_set_mic_gain(int db) { t5_audio_in_set_gain_db((float)db); }
