// Air sensors on the backpack bus, published to tsdb:
//   Sensirion SCD30 at 0x61: CO2 (NDIR), temperature, humidity. 2 s interval, set in the sensor.
//     Words are big-endian with a CRC-8 each (poly 0x31, init 0xFF). Command, stop, wait, then read
//     (no repeated start); it stretches the clock, and wants 100 kHz at most.
//   ScioSense ENS160 / ENS161 at 0x53 (or 0x52): metal-oxide gas sensor, AQI (UBA 1-5), TVOC, eCO2.
//     Standard mode, 1 s. Fed the SCD30's temperature and humidity while that's answering.
// Both are found by reading their ids (a bare ACK proves nothing on this bus), and found again
// after a replug.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
#include "t5desk/tsdb.h"
#include "t5desk/plat.h"
#include "sensors.h"

static const char *TAG = "air";
static i2c_master_bus_handle_t s_bus;
static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static i2c_master_dev_handle_t add_dev(uint8_t addr, uint32_t hz)
{
    i2c_device_config_t dc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr, .scl_speed_hz = hz,
                               .scl_wait_us = 50000 };
    i2c_master_dev_handle_t d = NULL;
    if (i2c_master_bus_add_device(s_bus, &dc, &d) != ESP_OK) {
        dc.scl_wait_us = 0;                   /* the controller's own timeout, if that's too long for it */
        if (i2c_master_bus_add_device(s_bus, &dc, &d) != ESP_OK) return NULL;
    }
    return d;
}

/* ---- SCD30 -------------------------------------------------------------------------------- */
static i2c_master_dev_handle_t s_scd;
static int s_ch_co2 = -1, s_ch_st = -1, s_ch_rh = -1;
static uint32_t s_scd_reads, s_scd_crc_bad, s_scd_nack, s_scd_last_ok, s_scd_press_ms;
static float s_scd_t = NAN, s_scd_rh = NAN, s_scd_press;
static int s_scd_fails;

static uint8_t crc8(const uint8_t *d, int n)
{
    uint8_t c = 0xFF;
    for (int i = 0; i < n; i++) {
        c ^= d[i];
        for (int b = 0; b < 8; b++) c = c & 0x80 ? (uint8_t)(c << 1 ^ 0x31) : (uint8_t)(c << 1);
    }
    return c;
}
static bool scd_cmd(uint16_t cmd, const uint16_t *arg)
{
    uint8_t b[5] = { cmd >> 8, cmd & 0xff };
    int n = 2;
    if (arg) { b[2] = *arg >> 8; b[3] = *arg & 0xff; b[4] = crc8(b + 2, 2); n = 5; }
    return i2c_master_transmit(s_scd, b, n, 200) == ESP_OK;
}
/* command, then nw words back (CRC-checked) */
static bool scd_read(uint16_t cmd, uint16_t *w, int nw)
{
    uint8_t b[18];
    if (!scd_cmd(cmd, NULL)) { s_scd_nack++; return false; }
    vTaskDelay(pdMS_TO_TICKS(4));
    if (i2c_master_receive(s_scd, b, (size_t)nw * 3, 200) != ESP_OK) { s_scd_nack++; return false; }
    s_scd_reads++;
    for (int i = 0; i < nw; i++) {
        if (crc8(b + 3 * i, 2) != b[3 * i + 2]) { s_scd_crc_bad++; return false; }
        w[i] = (uint16_t)(b[3 * i] << 8 | b[3 * i + 1]);
    }
    return true;
}
static float w2f(uint16_t hi, uint16_t lo) { uint32_t u = (uint32_t)hi << 16 | lo; float f; memcpy(&f, &u, 4); return f; }

static void scd_start(void)
{
    float hpa = sensors_pressure_hpa();
    uint16_t mbar = hpa > 700 && hpa < 1400 ? (uint16_t)lroundf(hpa) : 0;   /* 0: no pressure compensation */
    if (scd_cmd(0x0010, &mbar)) { s_scd_press = hpa; s_scd_press_ms = now_ms(); }
}
static bool scd_setup(void)
{
    s_scd = add_dev(0x61, 50000);
    if (!s_scd) return false;
    uint16_t fw;
    if (!scd_read(0xD100, &fw, 1)) { i2c_master_bus_rm_device(s_scd); s_scd = NULL; return false; }
    scd_start();
    char src[24];
    snprintf(src, sizeof src, "SCD30 @ 0x61");
    s_ch_co2 = tsdb_channel("scd30.co2", "CO2", "ppm", src, 0);
    s_ch_st = tsdb_channel("scd30.temp", "Air temp", "\xc2\xb0""C", src, 1);
    s_ch_rh = tsdb_channel("scd30.rh", "Humidity", "%", src, 1);
    s_scd_last_ok = now_ms();
    s_scd_fails = 0;
    ESP_LOGI(TAG, "SCD30 firmware %d.%d", fw >> 8, fw & 0xff);
    return true;
}
static void scd_lost(void)
{
    ESP_LOGW(TAG, "SCD30 stopped answering");
    i2c_master_bus_rm_device(s_scd);
    s_scd = NULL;
    s_scd_t = s_scd_rh = NAN;
    tsdb_set_live(s_ch_co2, false);
    tsdb_set_live(s_ch_st, false);
    tsdb_set_live(s_ch_rh, false);
}
static void scd_poll(uint32_t now)
{
    uint16_t r;
    if (!scd_read(0x0202, &r, 1)) { if (++s_scd_fails >= 4) scd_lost(); return; }
    s_scd_fails = 0;
    if (r == 1) {
        uint16_t w[6];
        if (scd_read(0x0300, w, 6)) {
            float co2 = w2f(w[0], w[1]), t = w2f(w[2], w[3]), rh = w2f(w[4], w[5]);
            if (co2 >= 150 && co2 < 40000 && t > -40   /* its first reading after a start is often 0 */ && t < 70 && rh >= 0 && rh <= 100) {
                tsdb_push(s_ch_co2, now, co2);
                tsdb_push(s_ch_st, now, t);
                tsdb_push(s_ch_rh, now, rh);
                s_scd_t = t;
                s_scd_rh = rh;
                s_scd_last_ok = now;
            }
        }
    }
    if ((int32_t)(now - s_scd_last_ok) > 15000) { scd_lost(); return; }           /* answering, but no data */
    float hpa = sensors_pressure_hpa();                                  /* keep its pressure compensation current */
    if (hpa > 700 && (int32_t)(now - s_scd_press_ms) > 600000 && fabsf(hpa - s_scd_press) > 2) scd_start();
}

/* ---- ENS160 / ENS161 ------------------------------------------------------------------------- */
static i2c_master_dev_handle_t s_ens;
static int s_ch_aqi = -1, s_ch_tvoc = -1, s_ch_eco2 = -1;
static volatile int s_ens_valid = -1;                 /* -1 absent, 0 normal, 1 warm-up, 2 initial start-up, 3 invalid */
static uint16_t s_ens_part;
static int s_ens_fails;
static uint32_t s_ens_comp_ms;

static esp_err_t ens_rd(uint8_t reg, uint8_t *b, size_t n) { return i2c_master_transmit_receive(s_ens, &reg, 1, b, n, 50); }
static esp_err_t ens_wr(uint8_t reg, const uint8_t *v, size_t n)
{
    uint8_t b[8] = { reg };
    memcpy(b + 1, v, n);
    return i2c_master_transmit(s_ens, b, n + 1, 50);
}
static bool ens_setup(uint8_t addr)
{
    s_ens = add_dev(addr, 400000);
    if (!s_ens) return false;
    uint8_t id[2];
    if (ens_rd(0x00, id, 2) != ESP_OK || (id[1] != 0x01 || (id[0] != 0x60 && id[0] != 0x61))) {
        i2c_master_bus_rm_device(s_ens); s_ens = NULL; return false;
    }
    s_ens_part = (uint16_t)(id[1] << 8 | id[0]);
    uint8_t m = 0;
    if (ens_rd(0x10, &m, 1) != ESP_OK || m != 0x02) {  /* not already sensing: reset, idle, then standard mode */
        m = 0xF0;                                      /* (a running one keeps its warm-up: 3 minutes saved) */
        ens_wr(0x10, &m, 1);
        vTaskDelay(pdMS_TO_TICKS(15));
        m = 0x01; ens_wr(0x10, &m, 1);
        vTaskDelay(pdMS_TO_TICKS(5));
        m = 0x02;
        if (ens_wr(0x10, &m, 1) != ESP_OK) { i2c_master_bus_rm_device(s_ens); s_ens = NULL; return false; }
    }
    char src[24];
    snprintf(src, sizeof src, "ENS%X @ 0x%02X", s_ens_part, addr);
    const char *p = s_ens_part == 0x0161 ? "ens161" : "ens160";
    char id_[32];
    snprintf(id_, sizeof id_, "%s.aqi", p);  s_ch_aqi = tsdb_channel(id_, "Air quality", "AQI", src, 0);
    snprintf(id_, sizeof id_, "%s.tvoc", p); s_ch_tvoc = tsdb_channel(id_, "TVOC", "ppb", src, 0);
    snprintf(id_, sizeof id_, "%s.eco2", p); s_ch_eco2 = tsdb_channel(id_, "eCO2", "ppm", src, 0);
    s_ens_fails = 0;
    s_ens_comp_ms = 0;
    s_ens_valid = 1;
    ESP_LOGI(TAG, "%s", src);
    return true;
}
static void ens_lost(void)
{
    ESP_LOGW(TAG, "ENS%X stopped answering", s_ens_part);
    i2c_master_bus_rm_device(s_ens);
    s_ens = NULL;
    s_ens_valid = -1;
    tsdb_set_live(s_ch_aqi, false);
    tsdb_set_live(s_ch_tvoc, false);
    tsdb_set_live(s_ch_eco2, false);
}
static void ens_poll(uint32_t now)
{
    uint8_t st;
    if (ens_rd(0x20, &st, 1) != ESP_OK) { if (++s_ens_fails >= 4) ens_lost(); return; }
    s_ens_fails = 0;
    s_ens_valid = st >> 2 & 3;
    if (st & 0x02) {                                   /* NEWDAT */
        uint8_t b[5];
        if (ens_rd(0x21, b, 5) == ESP_OK && (s_ens_valid == 0 || s_ens_valid == 2)) {
            int aqi = b[0] & 7;
            if (aqi >= 1 && aqi <= 5) {
                tsdb_push(s_ch_aqi, now, (float)aqi);
                tsdb_push(s_ch_tvoc, now, (float)(b[1] | b[2] << 8));
                tsdb_push(s_ch_eco2, now, (float)(b[3] | b[4] << 8));
            }
        }
    }
    if (s_scd && !isnan(s_scd_t) && (!s_ens_comp_ms || (int32_t)(now - s_ens_comp_ms) > 10000)) {   /* humidity and temperature compensation */
        uint16_t tk = (uint16_t)lroundf((s_scd_t + 273.15f) * 64), rh = (uint16_t)lroundf(s_scd_rh * 512);
        uint8_t v[4] = { tk & 0xff, tk >> 8, rh & 0xff, rh >> 8 };
        if (ens_wr(0x13, v, 4) == ESP_OK) s_ens_comp_ms = now;
    }
}

/* ---- the task ------------------------------------------------------------------------------- */
static void air_task(void *arg)
{
    (void)arg;
    uint32_t last_scan = 0, last_scd = 0, last_ens = 0;
    for (;;) {
        uint32_t now = now_ms();
        if (plat_exclusive_on()) { vTaskDelay(pdMS_TO_TICKS(200)); continue; }   /* a full-screen app has the Tab5 */
        if ((!s_scd || !s_ens) && now - last_scan > 3000) {
            last_scan = now;
            if (!s_scd) scd_setup();
            if (!s_ens && !ens_setup(0x53)) ens_setup(0x52);
        }
        if (s_scd && now - last_scd >= 500) { last_scd = now; scd_poll(now); }
        if (s_ens && now - last_ens >= 250) { last_ens = now; ens_poll(now); }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

void air_start(i2c_master_bus_handle_t bus)
{
    s_bus = bus;
    xTaskCreatePinnedToCoreWithCaps(air_task, "air", 4096, NULL, 5, NULL, tskNO_AFFINITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
int air_ens_validity(void) { return s_ens_valid; }
void air_stats(char *buf, size_t n)
{
    snprintf(buf, n, "scd30=%s reads=%lu crc_bad=%lu nack=%lu ens=%s valid=%d",
             s_scd ? "up" : "absent", (unsigned long)s_scd_reads, (unsigned long)s_scd_crc_bad, (unsigned long)s_scd_nack,
             s_ens ? (s_ens_part == 0x0161 ? "ENS161" : "ENS160") : "absent", s_ens_valid);
}
