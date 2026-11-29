// Thermal camera: Melexis MLX90640 (32 x 24, 55 or 110 degree) at 0x33 on the backpack bus.
// Melexis's own driver does the calibration (components/mlx90640); this file is the I2C layer it
// asks for, plus a task that reads each subpage (chess pattern, 4 Hz), turns it into temperatures
// and publishes the whole picture to the UI after every subpage. tsdb gets the hottest, coldest
// and centre spots.
#include <math.h>
#include <string.h>
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
#include "MLX90640_API.h"
#include "MLX90640_I2C_Driver.h"
#include "t5desk/plat.h"
#include "t5desk/tsdb.h"
#include "sensors.h"

static const char *TAG = "thermal";
#define ADDR 0x33
#define EMISSIVITY 0.95f
#define TA_SHIFT 8.f                       /* reflected temperature: ambient minus 8, open air (Melexis) */

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_dev;
static PSRAM_BSS uint16_t s_ee[832], s_ee2[832], s_frame[834];
static PSRAM_BSS paramsMLX90640 s_par;
static PSRAM_BSS float s_to[768], s_pub[768];
static SemaphoreHandle_t s_lock;
static volatile uint32_t s_seq;
static float s_ta_pub;
static int s_ch_max = -1, s_ch_min = -1, s_ch_mid = -1;
static uint32_t s_frames, s_bad_frames, s_i2c_err;
static float s_parity;                     /* running mean of (chess-even minus chess-odd): a subpage offset shows here */

/* ---- the I2C layer Melexis's driver calls (MLX90640_I2C_Driver.h) -------------------------- */
void MLX90640_I2CInit(void) {}
void MLX90640_I2CFreqSet(int freq) { (void)freq; }
int MLX90640_I2CGeneralReset(void) { return 0; }        /* only used to trigger step-mode measurements */
int MLX90640_I2CRead(uint8_t addr, uint16_t start, uint16_t n, uint16_t *data)
{
    (void)addr;
    static PSRAM_BSS uint8_t buf[512];
    while (n) {
        uint16_t k = n > 256 ? 256 : n;
        uint8_t a[2] = { start >> 8, start & 0xff };
        if (!s_dev || i2c_master_transmit_receive(s_dev, a, 2, buf, (size_t)k * 2, 100) != ESP_OK) { s_i2c_err++; return -MLX90640_I2C_NACK_ERROR; }
        for (int i = 0; i < k; i++) data[i] = (uint16_t)(buf[2 * i] << 8 | buf[2 * i + 1]);
        data += k; start += k; n -= k;
    }
    return 0;
}
int MLX90640_I2CWrite(uint8_t addr, uint16_t reg, uint16_t v)
{
    uint8_t b[4] = { reg >> 8, reg & 0xff, v >> 8, v & 0xff };
    if (!s_dev || i2c_master_transmit(s_dev, b, 4, 100) != ESP_OK) { s_i2c_err++; return -MLX90640_I2C_NACK_ERROR; }
    uint16_t back;
    if (MLX90640_I2CRead(addr, reg, 1, &back) != 0) return -MLX90640_I2C_NACK_ERROR;
    return back == v ? 0 : -MLX90640_I2C_WRITE_ERROR;
}

/* ---- the camera ----------------------------------------------------------------------------- */
static void drop_dev(void) { if (s_dev) i2c_master_bus_rm_device(s_dev); s_dev = NULL; }
static bool cam_setup(void)
{
    i2c_device_config_t dc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = ADDR, .scl_speed_hz = 400000 };
    if (i2c_master_bus_add_device(s_bus, &dc, &s_dev) != ESP_OK) { s_dev = NULL; return false; }
    uint16_t id[3];                                          /* device id words: not blank, not floating */
    if (MLX90640_I2CRead(ADDR, 0x2407, 3, id) != 0 || (id[0] == 0 && id[1] == 0) || id[0] == 0xFFFF) { drop_dev(); return false; }
    /* no CRC on the EEPROM, and the bus has been noisy: read it twice and insist they agree */
    bool same = false;
    for (int tries = 0; tries < 3 && !same; tries++)
        same = MLX90640_DumpEE(ADDR, s_ee) == 0 && MLX90640_DumpEE(ADDR, s_ee2) == 0 && !memcmp(s_ee, s_ee2, sizeof s_ee);
    if (!same) { ESP_LOGW(TAG, "EEPROM reads don't agree"); drop_dev(); return false; }
    int e = MLX90640_ExtractParameters(s_ee, &s_par);
    if (e != 0) { ESP_LOGW(TAG, "calibration rejected (%d)", e); drop_dev(); return false; }
    MLX90640_SetChessMode(ADDR);
    MLX90640_SetRefreshRate(ADDR, 0x03);                      /* 4 Hz per subpage */
    s_ch_max = tsdb_channel("mlx90640.max", "Hottest spot", "\xc2\xb0""C", "MLX90640 @ 0x33", 1);
    s_ch_min = tsdb_channel("mlx90640.min", "Coldest spot", "\xc2\xb0""C", "MLX90640 @ 0x33", 1);
    s_ch_mid = tsdb_channel("mlx90640.mid", "Centre spot", "\xc2\xb0""C", "MLX90640 @ 0x33", 1);
    ESP_LOGI(TAG, "MLX90640 id %04X%04X%04X", id[0], id[1], id[2]);
    return true;
}
static void cam_lost(void)
{
    ESP_LOGW(TAG, "MLX90640 stopped answering");
    drop_dev();
    if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY);
    s_seq = 0;
    if (s_lock) xSemaphoreGive(s_lock);
    tsdb_set_live(s_ch_max, false);
    tsdb_set_live(s_ch_min, false);
    tsdb_set_live(s_ch_mid, false);
}

static void thermal_task(void *arg)
{
    (void)arg;
    uint32_t last_scan = 0;
    int fails = 0, seen = 0;
    for (;;) {
        uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
        if (!s_dev) {
            if (now - last_scan > 3000) { last_scan = now; if (cam_setup()) { fails = 0; seen = 0; } }
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        uint16_t st;
        if (MLX90640_I2CRead(ADDR, MLX90640_STATUS_REG, 1, &st) != 0) { if (++fails >= 5) cam_lost(); vTaskDelay(pdMS_TO_TICKS(50)); continue; }
        if (!MLX90640_GET_DATA_READY(st)) { vTaskDelay(pdMS_TO_TICKS(20)); continue; }
        int sp = MLX90640_GetFrameData(ADDR, s_frame);
        if (sp < 0) { s_bad_frames++; if (sp == -MLX90640_I2C_NACK_ERROR && ++fails >= 5) cam_lost(); continue; }
        fails = 0;
        float ta = MLX90640_GetTa(s_frame, &s_par);
        if (!(ta > -40 && ta < 100)) { s_bad_frames++; continue; }
        MLX90640_CalculateTo(s_frame, &s_par, EMISSIVITY, ta - TA_SHIFT, s_to);
        seen |= 1 << (sp & 1);
        if (seen != 3) continue;                           /* both halves of the chess board, then publish */
        int mode = MLX90640_GetCurMode(ADDR);
        if (mode < 0) mode = 1;
        MLX90640_BadPixelsCorrection(s_par.brokenPixels, s_to, mode, &s_par);
        MLX90640_BadPixelsCorrection(s_par.outlierPixels, s_to, mode, &s_par);
        float mn = 1e9f, mx = -1e9f;
        bool ok = true;
        for (int i = 0; i < 768; i++) {
            float v = s_to[i];
            if (!(v > -60 && v < 400)) { ok = false; break; }
            if (v < mn) mn = v;
            if (v > mx) mx = v;
        }
        if (!ok) { s_bad_frames++; continue; }
        float ev = 0, od = 0;
        for (int i = 0; i < 768; i++) { if (((i >> 5) + (i & 31)) & 1) od += s_to[i]; else ev += s_to[i]; }
        s_parity = s_frames ? s_parity * 0.98f + (ev - od) / 384 * 0.02f : (ev - od) / 384;
        float mid = (s_to[11 * 32 + 15] + s_to[11 * 32 + 16] + s_to[12 * 32 + 15] + s_to[12 * 32 + 16]) / 4;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        memcpy(s_pub, s_to, sizeof s_pub);
        s_ta_pub = ta;
        if (++s_seq == 0) s_seq = 1;
        xSemaphoreGive(s_lock);
        s_frames++;
        tsdb_push(s_ch_max, now, mx);
        tsdb_push(s_ch_min, now, mn);
        tsdb_push(s_ch_mid, now, mid);
    }
}

void thermal_start(i2c_master_bus_handle_t bus)
{
    s_bus = bus;
    s_lock = xSemaphoreCreateMutex();
    xTaskCreatePinnedToCoreWithCaps(thermal_task, "thermal", 12288, NULL, 4, NULL, tskNO_AFFINITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
void thermal_stats(char *buf, size_t n)
{
    snprintf(buf, n, "mlx90640=%s frames=%lu bad=%lu i2c_err=%lu ta=%.2f parity=%+.3f",
             s_dev ? "up" : "absent", (unsigned long)s_frames, (unsigned long)s_bad_frames, (unsigned long)s_i2c_err, s_ta_pub, s_parity);
}

uint32_t plat_thermal_frame(float *px, float *ambient)
{
    if (!s_lock) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint32_t seq = s_seq;
    if (seq && px) memcpy(px, s_pub, sizeof s_pub);
    if (seq && ambient) *ambient = s_ta_pub;
    xSemaphoreGive(s_lock);
    return seq;
}
int plat_air_validity(void) { return air_ens_validity(); }
