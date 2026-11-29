// Platform pieces for the Lua runtime (plat.h): threads with PSRAM stacks, semaphores, calls
// onto the UI task, GPIO on the free header pins, and the backpack's I2C bus.
#include <stdio.h>
#include <string.h>
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "t5_ui/t5_ui.h"
#include "t5desk/plat.h"
#include "sensors.h"

/* ---- threads ---------------------------------------------------------------------------- */
typedef struct { void (*fn)(void *); void *arg; } start_t;
static void trampoline(void *p)
{
    start_t s = *(start_t *)p;
    free(p);
    s.fn(s.arg);
    printf("thread %s: %u bytes of its stack never used\n", pcTaskGetName(NULL), (unsigned)uxTaskGetStackHighWaterMark(NULL));
    vTaskDeleteWithCaps(NULL);
}
bool plat_thread(void (*fn)(void *), void *arg, int stack_kb, const char *name)
{
    start_t *s = malloc(sizeof *s);
    if (!s) return false;
    s->fn = fn;
    s->arg = arg;
    if (xTaskCreatePinnedToCoreWithCaps(trampoline, name, stack_kb * 1024, s, 4, NULL, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        free(s);
        return false;
    }
    return true;
}
void plat_thread_exit(void) { vTaskDeleteWithCaps(NULL); }

struct plat_sem { SemaphoreHandle_t h; };
plat_sem_t *plat_sem_new(void)
{
    plat_sem_t *s = malloc(sizeof *s);
    if (!s) return NULL;
    s->h = xSemaphoreCreateCounting(64, 0);
    if (!s->h) { free(s); return NULL; }
    return s;
}
void plat_sem_free(plat_sem_t *s) { if (!s) return; vSemaphoreDelete(s->h); free(s); }
void plat_sem_give(plat_sem_t *s) { if (s) xSemaphoreGive(s->h); }
bool plat_sem_take(plat_sem_t *s, int ms) { return s && xSemaphoreTake(s->h, ms < 0 ? portMAX_DELAY : pdMS_TO_TICKS(ms)) == pdTRUE; }
void plat_sleep_ms(int ms) { vTaskDelay(pdMS_TO_TICKS(ms > 0 ? ms : 1)); }
void plat_ui_sync(void (*fn)(void *), void *arg)
{
    if (t5_ui_on_ui_task()) { fn(arg); return; }
    t5_ui_sync(fn, arg, 10000);
}
bool plat_on_ui(void) { return t5_ui_on_ui_task(); }
void *plat_realloc(void *p, size_t n)
{
    if (!n) { heap_caps_free(p); return NULL; }
    return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

/* ---- GPIO -------------------------------------------------------------------------------- */
/* the M5-Bus header's free pins (t5_pins); not G3/G4 (the backpack's I2C), G35 (power key), or G0/G1/G49/G50
 * (the Ext header, where the keyboard plugs in). G2, G48 and G51 are free on the compact backpack but
 * carry the link or the mux reset on the other backpack variants. */
static const int PINS[] = { 2, 16, 17, 45, 47, 48, 51, 52 };
bool plat_gpio_allowed(int pin)
{
    for (size_t i = 0; i < sizeof PINS / sizeof PINS[0]; i++) if (PINS[i] == pin) return true;
    return false;
}
const char *plat_gpio_pins(void) { return "G2 G16 G17 G45 G47 G48 G51 G52"; }
bool plat_gpio_mode(int pin, int mode)
{
    if (!plat_gpio_allowed(pin)) return false;
    gpio_config_t c = {
        .pin_bit_mask = 1ULL << pin,
        .mode = mode == 1 ? GPIO_MODE_INPUT_OUTPUT : GPIO_MODE_INPUT,
        .pull_up_en = mode == 2,
        .pull_down_en = mode == 3,
        .intr_type = GPIO_INTR_DISABLE,
    };
    return gpio_config(&c) == ESP_OK;
}
bool plat_gpio_write(int pin, bool level) { return plat_gpio_allowed(pin) && gpio_set_level(pin, level) == ESP_OK; }
int plat_gpio_read(int pin) { return plat_gpio_allowed(pin) ? gpio_get_level(pin) : -1; }

/* ---- serial ports -------------------------------------------------------------------------- */
#include "driver/uart.h"
static const struct { uart_port_t num; int tx, rx, rts; } UARTS[2] = {
    { UART_NUM_1, 37, 38, UART_PIN_NO_CHANGE },     /* M5-Bus */
    { UART_NUM_2, 20, 21, 34 },                     /* RS-485, DIR on G34 */
};
static bool s_uart_open[2];
bool plat_uart_open(int port, int baud)
{
    if (port < 0 || port > 1 || s_uart_open[port] || baud < 300 || baud > 3000000) return false;
    uart_config_t c = { .baud_rate = baud, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
                        .stop_bits = UART_STOP_BITS_1, .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT };
    uart_port_t u = UARTS[port].num;
    if (uart_driver_install(u, 2048, 0, 0, NULL, 0) != ESP_OK) return false;
    if (uart_param_config(u, &c) != ESP_OK || uart_set_pin(u, UARTS[port].tx, UARTS[port].rx, UARTS[port].rts, UART_PIN_NO_CHANGE) != ESP_OK) {
        uart_driver_delete(u);
        return false;
    }
    if (port == 1) uart_set_mode(u, UART_MODE_RS485_HALF_DUPLEX);
    s_uart_open[port] = true;
    return true;
}
void plat_uart_close(int port)
{
    if (port < 0 || port > 1 || !s_uart_open[port]) return;
    uart_driver_delete(UARTS[port].num);
    s_uart_open[port] = false;
}
int plat_uart_write(int port, const void *data, size_t n)
{
    if (port < 0 || port > 1 || !s_uart_open[port]) return -1;
    return uart_write_bytes(UARTS[port].num, data, n);
}
int plat_uart_read(int port, void *buf, size_t n, int timeout_ms)
{
    if (port < 0 || port > 1 || !s_uart_open[port]) return -1;
    int got = uart_read_bytes(UARTS[port].num, buf, 1, pdMS_TO_TICKS(timeout_ms));
    if (got <= 0) return 0;
    if (n > 1) {
        int more = uart_read_bytes(UARTS[port].num, (uint8_t *)buf + 1, n - 1, pdMS_TO_TICKS(20));   /* what's already arriving */
        if (more > 0) got += more;
    }
    return got;
}

/* ---- I2C on the backpack bus (shared with the sensor service; the driver locks the bus) ---- */
static i2c_master_dev_handle_t dev_for(uint8_t addr)
{
    i2c_master_bus_handle_t bus = sensors_i2c_bus();
    if (!bus) return NULL;
    i2c_device_config_t dc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr, .scl_speed_hz = 100000 };
    i2c_master_dev_handle_t d = NULL;
    if (i2c_master_bus_add_device(bus, &dc, &d) != ESP_OK) return NULL;
    return d;
}
int plat_i2c_scan(uint8_t *found, int max)
{
    i2c_master_bus_handle_t bus = sensors_i2c_bus();
    if (!bus) return 0;
    int n = 0;
    for (int a = 0x08; a < 0x78 && n < max; a++)
        if (i2c_master_probe(bus, a, 20) == ESP_OK) found[n++] = a;
    return n;
}
bool plat_i2c_write(uint8_t addr, const uint8_t *data, size_t n)
{
    i2c_master_dev_handle_t d = dev_for(addr);
    if (!d) return false;
    bool ok = i2c_master_transmit(d, data, n, 50) == ESP_OK;
    i2c_master_bus_rm_device(d);
    return ok;
}
bool plat_i2c_read(uint8_t addr, const uint8_t *wr, size_t wn, uint8_t *rd, size_t rn)
{
    i2c_master_dev_handle_t d = dev_for(addr);
    if (!d) return false;
    bool ok = wn ? i2c_master_transmit_receive(d, wr, wn, rd, rn, 50) == ESP_OK : i2c_master_receive(d, rd, rn, 50) == ESP_OK;
    i2c_master_bus_rm_device(d);
    return ok;
}
