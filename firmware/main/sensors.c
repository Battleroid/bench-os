// Sensor service: the backpack's STEMMA QT bus (M5-Bus G3 SDA / G4 SCL, 5 V from EXT5V_EN)
// and the chip's own temperature sensor, published to tsdb channels.
//   BMP390 / BMP388 at 0x77 or 0x76 (chip id 0x60 / 0x50): temperature, pressure, altitude, 10 Hz.
//   ESP32-P4 die temperature: 1 Hz.
//   The air sensors (SCD30, ENS16x) are in air.c and the thermal camera (MLX90640) in thermal.c,
//   each on its own task on this bus.
// Sensors are found again after being unplugged and replugged (scanned every 2 s while absent).
#include <math.h>
#include <string.h>
#include "driver/i2c_master.h"
#include "driver/temperature_sensor.h"
/* the one handle there can be: the battery gauge reads it too (t5_battery's weak hook) */
static volatile temperature_sensor_handle_t s_tsens;
temperature_sensor_handle_t t5_shared_tsens(void) { return s_tsens; }
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
#include "t5_bsp/xpin.h"
#include "t5_pins/pins.h"
#include "t5desk/tsdb.h"
#include "t5desk/plat.h"
#include "sensors.h"

static const char *TAG = "sensors";
#define PIN_SDA 3
#define PIN_SCL 4
#define BUS_HZ 400000

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_bmp;
static uint8_t s_bmp_addr, s_bmp_id;
static int s_ch_t = -1, s_ch_p = -1, s_ch_a = -1, s_ch_chip = -1;
static double s_par[14];   /* t1 t2 t3 p1 .. p11 */
static float s_sea_hpa = 1013.25f;
static volatile float s_last_hpa;          /* for the SCD30's pressure compensation */

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static esp_err_t rd(i2c_master_dev_handle_t d, uint8_t reg, uint8_t *buf, size_t n)
{
    return i2c_master_transmit_receive(d, &reg, 1, buf, n, 50);
}
static esp_err_t wr(i2c_master_dev_handle_t d, uint8_t reg, uint8_t v)
{
    uint8_t b[2] = { reg, v };
    return i2c_master_transmit(d, b, 2, 50);
}

/* ---- BMP390 (Bosch BMP3 datasheet: NVM calibration and floating-point compensation) ---------- */
static bool bmp_setup(uint8_t addr)
{
    i2c_device_config_t dc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr, .scl_speed_hz = BUS_HZ };
    i2c_master_dev_handle_t d;
    if (i2c_master_bus_add_device(s_bus, &dc, &d) != ESP_OK) return false;
    uint8_t id = 0;
    if (rd(d, 0x00, &id, 1) != ESP_OK || (id != 0x60 && id != 0x50)) { i2c_master_bus_rm_device(d); return false; }
    wr(d, 0x7E, 0xB6);                       /* soft reset */
    vTaskDelay(pdMS_TO_TICKS(10));
    uint8_t c[21];
    if (rd(d, 0x31, c, sizeof c) != ESP_OK) { i2c_master_bus_rm_device(d); return false; }
    uint16_t T1 = c[0] | c[1] << 8, T2 = c[2] | c[3] << 8, P5 = c[11] | c[12] << 8, P6 = c[13] | c[14] << 8;
    int8_t T3 = c[4], P3 = c[9], P4 = c[10], P7 = c[15], P8 = c[16], P10 = c[19], P11 = c[20];
    int16_t P1 = c[5] | c[6] << 8, P2 = c[7] | c[8] << 8, P9 = c[17] | c[18] << 8;
    s_par[0] = T1 * 256.0;
    s_par[1] = T2 / 1073741824.0;
    s_par[2] = T3 / 281474976710656.0;
    s_par[3] = (P1 - 16384) / 1048576.0;
    s_par[4] = (P2 - 16384) / 536870912.0;
    s_par[5] = P3 / 4294967296.0;
    s_par[6] = P4 / 137438953472.0;
    s_par[7] = P5 * 8.0;
    s_par[8] = P6 / 64.0;
    s_par[9] = P7 / 256.0;
    s_par[10] = P8 / 32768.0;
    s_par[11] = P9 / 281474976710656.0;
    s_par[12] = P10 / 281474976710656.0;
    s_par[13] = P11 / 36893488147419103232.0;
    wr(d, 0x1C, (1 << 3) | 3);               /* osr_t x2, osr_p x8 */
    wr(d, 0x1D, 0x03);                       /* 25 Hz output rate */
    wr(d, 0x1F, 2 << 1);                     /* IIR coefficient 3 */
    wr(d, 0x1B, 0x33);                       /* normal mode, pressure + temperature on */
    s_bmp = d;
    s_bmp_addr = addr;
    s_bmp_id = id;
    char src[24];
    snprintf(src, sizeof src, "%s @ 0x%02X", id == 0x60 ? "BMP390" : "BMP388", addr);
    s_ch_t = tsdb_channel("bmp390.temp", "Temperature", "\xc2\xb0""C", src, 2);
    s_ch_p = tsdb_channel("bmp390.press", "Pressure", "hPa", src, 2);
    s_ch_a = tsdb_channel("bmp390.alt", "Altitude", "m", src, 1);
    ESP_LOGI(TAG, "%s", src);
    vTaskDelay(pdMS_TO_TICKS(150));          /* let the IIR filter settle before the first sample */
    return true;
}

static bool bmp_read(float *t_c, float *p_pa)
{
    uint8_t b[6];
    if (rd(s_bmp, 0x04, b, 6) != ESP_OK) return false;
    double up = b[0] | b[1] << 8 | (uint32_t)b[2] << 16, ut = b[3] | b[4] << 8 | (uint32_t)b[5] << 16;
    const double *q = s_par;
    double pd1 = ut - q[0], pd2 = pd1 * q[1], t = pd2 + pd1 * pd1 * q[2];
    double o1 = q[7] + q[8] * t + q[9] * t * t + q[10] * t * t * t;
    double o2 = up * (q[3] + q[4] * t + q[5] * t * t + q[6] * t * t * t);
    double p = o1 + o2 + up * up * (q[11] + q[12] * t) + up * up * up * q[13];
    if (t < -40 || t > 85 || p < 30000 || p > 125000) return false;   /* garbage while unplugging */
    *t_c = (float)t;
    *p_pa = (float)p;
    return true;
}

static void bmp_lost(void)
{
    ESP_LOGW(TAG, "BMP390 at 0x%02X stopped answering", s_bmp_addr);
    i2c_master_bus_rm_device(s_bmp);
    s_bmp = NULL;
    s_last_hpa = 0;
    tsdb_set_live(s_ch_t, false);
    tsdb_set_live(s_ch_p, false);
    tsdb_set_live(s_ch_a, false);
}

static void sensor_task(void *arg)
{
    (void)arg;
    temperature_sensor_handle_t ts = s_tsens;           /* installed by sensors_start, before the battery gauge starts */
    if (ts)
        s_ch_chip = tsdb_channel("tab5.chip", "Chip temp", "\xc2\xb0""C", "ESP32-P4", 1);
    uint32_t last_scan = 0, last_chip = 0;
    int fails = 0;
    for (;;) {
        uint32_t now = now_ms();
        if (plat_exclusive_on()) { vTaskDelay(pdMS_TO_TICKS(200)); continue; }   /* a full-screen app has the Tab5 */
        if (!s_bmp && now - last_scan > 2000) {
            last_scan = now;
            if (!bmp_setup(0x77)) bmp_setup(0x76);
        }
        if (s_bmp) {
            float t, p;
            if (bmp_read(&t, &p)) {
                fails = 0;
                tsdb_push(s_ch_t, now, t);
                tsdb_push(s_ch_p, now, p / 100.f);
                s_last_hpa = p / 100.f;
                tsdb_push(s_ch_a, now, 44330.f * (1.f - powf(p / 100.f / s_sea_hpa, 0.1903f)));
            } else if (++fails >= 3) { bmp_lost(); fails = 0; }
        }
        if (ts && now - last_chip >= 1000) {
            last_chip = now;
            float c;
            if (temperature_sensor_get_celsius(ts, &c) == ESP_OK) tsdb_push(s_ch_chip, now, c);
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

void sensors_start(void)
{
    temperature_sensor_handle_t ts = NULL;
    temperature_sensor_config_t tc = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
    if (temperature_sensor_install(&tc, &ts) == ESP_OK && temperature_sensor_enable(ts) == ESP_OK) s_tsens = ts;
    t5_xpin_output(T5_XP_EXT5V_EN, true);    /* backpack power */
    i2c_master_bus_config_t bc = {
        .i2c_port = -1,                      /* any free controller; the internal bus has its own */
        .sda_io_num = PIN_SDA, .scl_io_num = PIN_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    if (i2c_new_master_bus(&bc, &s_bus) != ESP_OK) { ESP_LOGE(TAG, "no I2C controller for the backpack bus"); return; }
    /* PSRAM stack: I2C reads and the PSRAM time-series store (XIP from PSRAM covers file writes) */
    xTaskCreatePinnedToCoreWithCaps(sensor_task, "sensors", 4096, NULL, 6, NULL, tskNO_AFFINITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    air_start(s_bus);
    thermal_start(s_bus);
}

void sensors_set_sea_level(float hpa) { if (hpa > 800 && hpa < 1200) s_sea_hpa = hpa; }
i2c_master_bus_handle_t sensors_i2c_bus(void) { return s_bus; }
float sensors_pressure_hpa(void) { return s_last_hpa; }
