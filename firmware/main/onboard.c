// The Tab5's own sensors, published to tsdb like the backpack's:
//   BMI270 (6-axis): acceleration (g) and rotation (degrees a second) on the chip's axes, tilt
//     (pitch and roll from gravity), and its die temperature. 10 Hz.
//   Battery (the INA226 gauge): charge, pack voltage and current. 1 Hz.
//   Microphones: the sound level in dBFS (RMS, 100 ms windows). The mic only opens while
//     something wants the reading (a chart on screen, the recorder, Sound Meter, an alert): it
//     lights the mic indicator, and it can't run while Sound Recorder has the mic.
// Everything rests while a full-screen app has the Tab5 (plat_exclusive).
#include <math.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "t5_audio/audio.h"
#include "t5_imu/t5_imu.h"
#include "t5desk/plat.h"
#include "t5desk/tsdb.h"
#include "sensors.h"

static const char *TAG = "onboard";
static int s_ax = -1, s_ay = -1, s_az = -1, s_gx = -1, s_gy = -1, s_gz = -1, s_pitch = -1, s_roll = -1, s_itemp = -1;
static int s_bpct = -1, s_bv = -1, s_bma = -1, s_mic = -1;
static volatile uint32_t s_mic_want_ms;      /* plat_mic_meter: Sound Meter asked */

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
static bool wanted(int ch, uint32_t now, uint32_t within)
{
    uint32_t t = tsdb_seen(ch);
    return t && (int32_t)(now - t) < (int32_t)within;
}
void plat_mic_meter(void) { s_mic_want_ms = now_ms() | 1; }

/* ---- the microphone level ------------------------------------------------------------------- */
static t5_audio_in_t *s_in;
static bool s_in_was_open;                     /* reset the window when the mic (re)opens */
static int16_t *s_pcm;
#define MIC_RATE 16000
#define MIC_N (MIC_RATE / 10)                  /* 100 ms */
static void mic_poll(uint32_t now)
{
    bool want = (s_mic_want_ms && (int32_t)(now - s_mic_want_ms) < 3000) || wanted(s_mic, now, 5000);
    if (want && !s_in) {
        if (t5_audio_in_active()) return;      /* Sound Recorder has it */
        t5_audio_in_cfg_t c = { .rate = MIC_RATE, .channels = 1, .aec = false, .buffer_ms = 300 };
        if (t5_audio_in_open(&c, &s_in) != T5_OK) { s_in = NULL; return; }
        s_in_was_open = false;
        tsdb_set_live(s_mic, true);
    } else if (!want && s_in) {
        t5_audio_in_close(s_in);
        s_in = NULL;
        return;
    }
    if (!s_in) return;
    /* RMS over whole 100 ms windows (one reading each), skipping the first 300 ms: the
     * converter pops as it starts */
    static double sum;
    static int count, windows;
    if (!s_in_was_open) { sum = 0; count = 0; windows = 0; s_in_was_open = true; }
    int n = t5_audio_in_read(s_in, s_pcm, MIC_N * 2, 0);
    if (n <= 0) return;
    for (int i = 0; i < n / 2; i++) sum += (double)s_pcm[i] * s_pcm[i];
    count += n / 2;
    if (count < MIC_N) return;
    double rms = sqrt(sum / count) / 32768.0;
    sum = 0;
    count = 0;
    if (++windows <= 3) return;
    tsdb_push(s_mic, now, (float)(rms > 1e-5 ? 20 * log10(rms) : -100.0));
}

static void onboard_task(void *arg)
{
    (void)arg;
    uint32_t last_bat = 0, last_imu = 0;
    bool imu_up = false;
    for (;;) {
        uint32_t now = now_ms();
        if (plat_exclusive_on()) {
            if (s_in) { t5_audio_in_close(s_in); s_in = NULL; }
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        if (now - last_imu >= 100) {
            last_imu = now;
            bool ready = t5_imu_status() == T5_IMU_READY;
            if (ready && !imu_up) {
                imu_up = true;
                const char *src = "BMI270 (inside)";
                s_ax = tsdb_channel("imu.ax", "Accel X", "g", src, 3);
                s_ay = tsdb_channel("imu.ay", "Accel Y", "g", src, 3);
                s_az = tsdb_channel("imu.az", "Accel Z", "g", src, 3);
                s_gx = tsdb_channel("imu.gx", "Rotation X", "\xc2\xb0/s", src, 1);
                s_gy = tsdb_channel("imu.gy", "Rotation Y", "\xc2\xb0/s", src, 1);
                s_gz = tsdb_channel("imu.gz", "Rotation Z", "\xc2\xb0/s", src, 1);
                s_pitch = tsdb_channel("imu.pitch", "Pitch", "\xc2\xb0", src, 1);
                s_roll = tsdb_channel("imu.roll", "Roll", "\xc2\xb0", src, 1);
                s_itemp = tsdb_channel("imu.temp", "Inside temp", "\xc2\xb0""C", src, 1);
                ESP_LOGI(TAG, "BMI270 publishing");
            }
            t5_imu_accel_t a;
            t5_imu_gyro_t g;
            if (ready && t5_imu_read_accel(&a) == T5_OK) {
                float x = a.x / 1000.f, y = a.y / 1000.f, z = a.z / 1000.f;
                tsdb_push(s_ax, now, x);
                tsdb_push(s_ay, now, y);
                tsdb_push(s_az, now, z);
                tsdb_push(s_pitch, now, atan2f(x, sqrtf(y * y + z * z)) * 57.29578f);
                tsdb_push(s_roll, now, atan2f(y, -z) * 57.29578f);   /* the chip faces down: flat reads 0 */
            }
            if (ready && t5_imu_read_gyro(&g) == T5_OK) {
                tsdb_push(s_gx, now, g.x / 10.f);
                tsdb_push(s_gy, now, g.y / 10.f);
                tsdb_push(s_gz, now, g.z / 10.f);
            }
            int32_t cc;
            if (ready && now % 1000 < 100 && t5_imu_read_temp(&cc) == T5_OK) tsdb_push(s_itemp, now, cc / 100.f);
        }
        if (now - last_bat >= 1000) {
            last_bat = now;
            plat_battery_t b;
            plat_battery(&b);
            if (b.ready) {
                if (s_bpct < 0) {
                    s_bpct = tsdb_channel("bat.pct", "Battery", "%", "INA226 (battery)", 0);
                    s_bv = tsdb_channel("bat.v", "Battery voltage", "V", "INA226 (battery)", 2);
                    s_bma = tsdb_channel("bat.ma", "Battery current", "mA", "INA226 (battery)", 0);
                }
                if (b.percent >= 0) tsdb_push(s_bpct, now, (float)b.percent);
                tsdb_push(s_bv, now, b.mv / 1000.f);
                tsdb_push(s_bma, now, (float)b.ma);
            }
        }
        mic_poll(now);
        vTaskDelay(pdMS_TO_TICKS(s_in ? 20 : 50));
    }
}

void onboard_start(void)
{
    s_mic = tsdb_channel("mic.level", "Sound level", "dBFS", "Microphones (inside)", 1);
    tsdb_set_live(s_mic, false);                /* live once it opens */
    s_pcm = heap_caps_malloc(MIC_N * 2, MALLOC_CAP_SPIRAM);
    xTaskCreatePinnedToCoreWithCaps(onboard_task, "onboard", 4096, NULL, 4, NULL, 0, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
