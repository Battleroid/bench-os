// System sounds: original synthesized set (same recipes as the design spec's Web Audio
// sketches), rendered to 16-bit mono at 24 kHz and played through t5_audio on a sound task.
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
#include "t5_audio/audio.h"
#include "sound.h"

#define RATE 24000
#define MAX_MS 1800
#define LV_MIN_INT(a, b) ((a) < (b) ? (a) : (b))
static const char *TAG = "sound";
static QueueHandle_t s_q;
static int16_t *s_buf;
static int s_volume = 60;

typedef enum { W_SINE, W_SQUARE, W_TRI } wave_t;

static void tone(float *acc, int n, float f0, float f1, float dur, wave_t w, float vol, float t0)
{
    int a = (int)(t0 * RATE), len = (int)(dur * RATE);
    double ph = 0;
    for (int i = 0; i < len && a + i < n; i++) {
        float t = (float)i / len, f = f0 * powf(f1 / f0, t);
        ph += f / RATE;
        float x = (float)(ph - floor(ph));
        float s = w == W_SINE ? sinf(6.2831853f * x) : w == W_SQUARE ? (x < 0.5f ? 1.f : -1.f) : 4.f * fabsf(x - 0.5f) - 1.f;
        float env = (i < RATE / 200 ? (float)i / (RATE / 200) : 1.f) * expf(-5.f * t);
        acc[a + i] += s * vol * env;
    }
}

static void noise(float *acc, int n, float dur, float lp_hz, float vol, float t0)
{
    int a = (int)(t0 * RATE), len = (int)(dur * RATE);
    float y = 0, k = 1.f - expf(-6.2831853f * lp_hz / RATE);
    for (int i = 0; i < len && a + i < n; i++) {
        float t = (float)i / len, x = (float)(esp_random() & 0xffff) / 32768.f - 1.f;
        y += k * (x - y);
        acc[a + i] += y * vol * (1 - t) * (1 - t);
    }
}

static int render(const char *ev, float *acc, int n)
{
    memset(acc, 0, n * sizeof *acc);
    float len = 0.2f;
    if (!strcmp(ev, "startup")) {
        const float f[] = { 349.2f, 440.f, 523.3f, 659.3f };
        for (int i = 0; i < 4; i++) tone(acc, n, f[i], f[i], 1.6f, W_SINE, 0.16f, i * 0.03f);
        tone(acc, n, 174.6f, 174.6f, 1.7f, W_TRI, 0.12f, 0);
        len = 1.75f;
    } else if (!strcmp(ev, "click")) { noise(acc, n, 0.012f, 4000, 0.7f, 0); len = 0.02f; }      /* release */
    else if (!strcmp(ev, "press")) { noise(acc, n, 0.010f, 1800, 0.55f, 0); tone(acc, n, 1200, 900, 0.012f, W_SQUARE, 0.05f, 0); len = 0.02f; }
    else if (!strcmp(ev, "menu")) { noise(acc, n, 0.006f, 6000, 0.30f, 0); len = 0.01f; }        /* item highlight */
    else if (!strcmp(ev, "menu_open")) { noise(acc, n, 0.045f, 3500, 0.22f, 0); len = 0.05f; }
    else if (!strcmp(ev, "drag")) { noise(acc, n, 0.09f, 1200, 0.30f, 0); tone(acc, n, 300, 420, 0.06f, W_TRI, 0.08f, 0); len = 0.1f; }
    else if (!strcmp(ev, "drop")) { tone(acc, n, 260, 150, 0.06f, W_TRI, 0.22f, 0); noise(acc, n, 0.03f, 900, 0.35f, 0); len = 0.07f; }
    else if (!strcmp(ev, "open")) { tone(acc, n, 420, 900, 0.09f, W_TRI, 0.25f, 0); len = 0.1f; }
    else if (!strcmp(ev, "close")) { tone(acc, n, 900, 380, 0.09f, W_TRI, 0.25f, 0); len = 0.1f; }
    else if (!strcmp(ev, "collapse")) { noise(acc, n, 0.06f, 2500, 0.3f, 0); tone(acc, n, 700, 1400, 0.05f, W_SQUARE, 0.08f, 0); len = 0.07f; }
    else if (!strcmp(ev, "alert")) { tone(acc, n, 880, 880, 0.09f, W_SQUARE, 0.14f, 0); tone(acc, n, 660, 660, 0.12f, W_SQUARE, 0.14f, 0.11f); len = 0.25f; }
    else if (!strcmp(ev, "volume")) { tone(acc, n, 880, 880, 0.10f, W_SQUARE, 0.16f, 0); len = 0.12f; }   /* a sample at the new level */
    else if (!strcmp(ev, "trash")) { noise(acc, n, 0.22f, 1800, 0.6f, 0); noise(acc, n, 0.12f, 600, 0.5f, 0.08f); len = 0.25f; }
    else if (!strcmp(ev, "message")) { tone(acc, n, 1318.5f, 1318.5f, 0.12f, W_SINE, 0.2f, 0); tone(acc, n, 1760, 1760, 0.18f, W_SINE, 0.16f, 0.1f); len = 0.3f; }
    else if (!strcmp(ev, "record")) {
        tone(acc, n, 523, 523, 0.07f, W_SQUARE, 0.1f, 0); tone(acc, n, 523, 523, 0.07f, W_SQUARE, 0.1f, 0.12f);
        tone(acc, n, 784, 784, 0.12f, W_SQUARE, 0.1f, 0.24f); len = 0.38f;
    } else return 0;
    return LV_MIN_INT((int)(len * RATE), n);
}

static void sound_task(void *arg)
{
    (void)arg;
    int n = RATE * MAX_MS / 1000;
    float *acc = heap_caps_malloc(n * sizeof(float), MALLOC_CAP_SPIRAM);
    s_buf = heap_caps_malloc(n * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (!acc || !s_buf) { ESP_LOGE(TAG, "no memory"); vTaskDeleteWithCaps(NULL); }
    char ev[16];
    for (;;) {
        if (xQueueReceive(s_q, ev, portMAX_DELAY) != pdTRUE) continue;
        int len = render(ev, acc, n);
        if (len <= 0 || s_volume == 0) continue;
        for (int i = 0; i < len; i++) {
            float v = acc[i] * 32767.f;
            s_buf[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
        t5_audio_out_cfg_t c = { .rate = RATE, .channels = 1, .buffer_ms = 100 };
        t5_audio_out_t *o;
        if (t5_audio_out_open_usage(&c, T5_AUDIO_USAGE_ALERT, &o) != T5_OK) continue;
        t5_audio_out_set_volume(o, s_volume);
        t5_audio_out_write(o, s_buf, len * 2, 2000);
        t5_audio_out_drain(o, 2000);
        t5_audio_out_close(o);
    }
}

void sound_init(void)
{
    if (t5_audio_init() != T5_OK) { ESP_LOGW(TAG, "audio unavailable"); return; }
    s_q = xQueueCreate(4, 16);
    /* PSRAM stack: it only mixes and writes to the codec */
    xTaskCreatePinnedToCoreWithCaps(sound_task, "sound", 4096, NULL, 4, NULL, tskNO_AFFINITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

void sound_play(const char *ev)
{
    if (!s_q) return;
    char b[16] = { 0 };
    strncpy(b, ev, sizeof b - 1);
    xQueueSend(s_q, b, 0);
}

void sound_set_volume(int pct) { s_volume = pct < 0 ? 0 : pct > 100 ? 100 : pct; }
