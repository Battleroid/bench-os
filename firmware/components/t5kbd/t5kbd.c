// Tab5 keyboard driver. Bit-banged I2C on G0 (SDA) / G1 (SCL): the keyboard is
// polled every 15 ms while typing (30 ms when idle), and both hardware I2C controllers are kept for the
// internal bus and the sensor backpack.
#include <stdio.h>
#include <string.h>
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "t5_bsp/xpin.h"
#include "t5_pins/pins.h"
#include "t5_ui/t5_ui.h"
#include "t5kbd.h"

static const char *TAG = "t5kbd";
#define PIN_SDA 0
#define PIN_SCL 1
#define ADDR    0x6D
#define REG_KEY 0x20
#define POLL_MS 15
#define POLL_IDLE_MS 30      /* after 3 s without keys: each read busy-waits about 0.5 ms */
#define HALF_US 5            /* about 80 kHz */

/* ---- bit-banged I2C (open drain: drive low, release high) ------------------------------- */
static inline void sda(int v) { gpio_set_level(PIN_SDA, v); }
static inline void scl(int v)
{
    gpio_set_level(PIN_SCL, v);
    if (v) {   /* clock stretching: the keyboard's MCU may hold SCL low while it prepares data */
        for (int i = 0; i < 1000 && !gpio_get_level(PIN_SCL); i++) esp_rom_delay_us(1);
    }
    esp_rom_delay_us(HALF_US);
}
static inline int sda_in(void) { return gpio_get_level(PIN_SDA); }
static void i2c_start(void) { sda(1); scl(1); sda(0); esp_rom_delay_us(HALF_US); scl(0); }
static void i2c_stop(void) { sda(0); scl(1); sda(1); esp_rom_delay_us(HALF_US); }
static bool i2c_wr(uint8_t b)
{
    for (int i = 7; i >= 0; i--) { sda((b >> i) & 1); scl(1); scl(0); }
    sda(1); scl(1);
    bool ack = sda_in() == 0;
    scl(0);
    return ack;
}
static uint8_t i2c_rd(bool ack)
{
    uint8_t b = 0;
    sda(1);
    for (int i = 0; i < 8; i++) { scl(1); b = (b << 1) | sda_in(); scl(0); }
    sda(ack ? 0 : 1); scl(1); scl(0); sda(1);
    return b;
}
static SemaphoreHandle_t s_bus;
/* SDA held low by a half-finished transfer: clock it out (up to 9 pulses), then stop. */
static void bus_recover(void)
{
    sda(1);
    for (int i = 0; i < 9 && !sda_in(); i++) { scl(0); scl(1); }
    i2c_stop();
}
static int read_reg_locked(uint8_t reg)
{
    i2c_start();
    if (!i2c_wr(ADDR << 1)) { i2c_stop(); return -1; }
    i2c_wr(reg);
    i2c_start();
    if (!i2c_wr((ADDR << 1) | 1)) { i2c_stop(); return -1; }
    int v = i2c_rd(false);
    i2c_stop();
    return v;
}
static int read_reg(uint8_t reg)
{
    xSemaphoreTake(s_bus, portMAX_DELAY);
    if (!sda_in()) bus_recover();
    int v = read_reg_locked(reg);
    xSemaphoreGive(s_bus);
    return v;
}

/* ---- key map (KEYBOARD.md): base, and the Aa/sym layer ---------------------------------- */
#define K_ESC   LV_KEY_ESC
#define K_DEL   LV_KEY_DEL
#define K_BS    LV_KEY_BACKSPACE
#define K_ENTER LV_KEY_ENTER
#define K_UP    LV_KEY_UP
#define K_DOWN  LV_KEY_DOWN
#define K_LEFT  LV_KEY_LEFT
#define K_RIGHT LV_KEY_RIGHT
#define K_TAB   LV_KEY_NEXT
enum { M_SYM = 1, M_SHIFT, M_CTRL, M_ALT };   /* modifier markers in the base map */

static const uint32_t BASE[5][14] = {
    { K_ESC, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '+', K_DEL },
    { '`', '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '[', ']', '\\' },
    { K_TAB, 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', ';', '\'', K_BS },
    { M_SYM, M_SHIFT, 'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', K_UP, '_', K_ENTER },
    { M_CTRL, M_ALT, 'z', 'x', 'c', 'v', 'b', 'n', 'm', '.', K_LEFT, K_DOWN, K_RIGHT, ' ' },
};
/* The blue second legends; 0 = same as base. */
static const uint32_t ALT[5][14] = {
    { 0 },
    { '~', '?', 0, 0, 0, 0, 0, 0, '/', '<', '>', '{', '}', '|' },
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, ':', '"', 0 },
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, '=', 0 },
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, ',', 0, 0, 0, 0 },
};

static uint8_t s_mods;
static bool s_present;
static t5kbd_hook_t s_hook;
static void *s_hook_arg;
static QueueHandle_t s_keys;      /* uint32_t LVGL keys for the keypad indev */
static lv_indev_t *s_indev;

static uint32_t translate(uint8_t code, uint8_t *mod_bit)
{
    int r = code >> 4, c = code & 0x0F;
    *mod_bit = 0;
    if (r > 4 || c > 13) return 0;
    uint32_t k = BASE[r][c];
    switch (k) {
    case M_SYM: *mod_bit = T5KBD_MOD_SYM; return 0;
    case M_SHIFT: *mod_bit = T5KBD_MOD_SHIFT; return 0;
    case M_CTRL: *mod_bit = T5KBD_MOD_CTRL; return 0;
    case M_ALT: *mod_bit = T5KBD_MOD_ALT; return 0;
    }
    bool layer = s_mods & (T5KBD_MOD_SYM | T5KBD_MOD_SHIFT);
    if (layer && ALT[r][c]) return ALT[r][c];
    if ((s_mods & T5KBD_MOD_SHIFT) && k >= 'a' && k <= 'z') return k - 32;
    return k;
}

static void poll_task(void *arg)
{
    (void)arg;
    int last = 0xFF;
    uint32_t misses = 0;
    TickType_t busy_until = 0;            /* poll fast while typing, at half the rate when idle */
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS((int32_t)(xTaskGetTickCount() - busy_until) < 0 ? POLL_MS : POLL_IDLE_MS));
        int v = read_reg(REG_KEY);
        if (v >= 0 && v != 0xFF) busy_until = xTaskGetTickCount() + pdMS_TO_TICKS(3000);
        if (v < 0) {
            if (s_present && ++misses > 20) { s_present = false; ESP_LOGW(TAG, "keyboard gone"); }
            continue;
        }
        if (!s_present) { s_present = true; ESP_LOGI(TAG, "keyboard at 0x%02X", ADDR); }
        misses = 0;
        if (v == last) continue;
        last = v;
        if (v == 0xFF) continue;
        t5kbd_event_t ev = { .code = v & 0x7F, .down = v & 0x80 };
        uint8_t mod;
        ev.key = translate(ev.code, &mod);
        if (mod) { if (ev.down) s_mods |= mod; else s_mods &= ~mod; }
        ev.mods = s_mods;
        /* The hook sees every event first and may claim it (Ctrl/Alt chords, and the keys that
         * drive an open menu or alert); the rest go to LVGL's keypad queue. */
        bool claimed = s_hook && s_hook(&ev, s_hook_arg);
        if (!claimed && ev.down && ev.key && !(s_mods & (T5KBD_MOD_CTRL | T5KBD_MOD_ALT))) xQueueSend(s_keys, &ev.key, 0);
    }
}

/* LVGL keypad: one press+release per queued key. */
static void kp_read(lv_indev_t *in, lv_indev_data_t *d)
{
    (void)in;
    static uint32_t pending;
    static bool pressed;
    if (pressed) { d->key = pending; d->state = LV_INDEV_STATE_RELEASED; pressed = false; d->continue_reading = uxQueueMessagesWaiting(s_keys) > 0; return; }
    uint32_t k;
    if (xQueueReceive(s_keys, &k, 0) == pdTRUE) { pending = k; pressed = true; d->key = k; d->state = LV_INDEV_STATE_PRESSED; d->continue_reading = true; return; }
    d->key = pending;
    d->state = LV_INDEV_STATE_RELEASED;
}

static void make_indev(void *arg)
{
    (void)arg;
    s_indev = lv_indev_create();
    lv_indev_set_type(s_indev, LV_INDEV_TYPE_KEYPAD);
    lv_indev_set_read_cb(s_indev, kp_read);
    lv_indev_set_group(s_indev, lv_group_get_default());
}

t5_err_t t5kbd_init(void)
{
    T5_RETURN_ON_ERR(t5_xpin_output(T5_XP_EXT5V_EN, true));
    vTaskDelay(pdMS_TO_TICKS(100));
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << PIN_SDA) | (1ULL << PIN_SCL),
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    if (gpio_config(&io) != ESP_OK) return T5_ERR_IO;
    s_bus = xSemaphoreCreateMutex();
    sda(1); scl(1);
    s_keys = xQueueCreate(32, sizeof(uint32_t));
    if (!s_keys) return T5_ERR_NO_MEM;
    s_present = read_reg(0xFF) == ADDR;
    ESP_LOGI(TAG, "keyboard %s", s_present ? "found at 0x6D (G0/G1)" : "not found yet");
    T5_RETURN_ON_ERR(t5_ui_sync(make_indev, NULL, 1000));
    if (xTaskCreate(poll_task, "t5kbd", 3072, NULL, 5, NULL) != pdPASS) return T5_ERR_NO_MEM;
    return T5_OK;
}

bool t5kbd_present(void) { return s_present; }
void t5kbd_debug(void)
{
    printf("KBDDBG ext5v_out=%d sda=%d scl=%d", t5_xpin_out_level(T5_XP_EXT5V_EN), sda_in(), gpio_get_level(PIN_SCL));
    xSemaphoreTake(s_bus, portMAX_DELAY);
    i2c_start();
    bool a = i2c_wr(ADDR << 1);
    i2c_stop();
    xSemaphoreGive(s_bus);
    printf(" ack_w=%d reg_ff=%d reg_20=%d\n", a, read_reg(0xFF), read_reg(REG_KEY));
}
void t5kbd_set_hook(t5kbd_hook_t fn, void *arg) { s_hook = fn; s_hook_arg = arg; }
