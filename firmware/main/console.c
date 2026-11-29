// Serial console on the USB-C port (USB Serial/JTAG). Commands:
//   stats   frame rate, render time, free internal RAM and PSRAM (one line)
//   shot    screenshot: "SHOT <w> <h>", base64 RGB565 lines, "SHOT END" (tools/shot.py)
//   keys    toggle logging of keyboard events
#include <stdio.h>
#include <string.h>
#include "esp_console.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "mbedtls/base64.h"
#include "lvgl.h"
#include "t5_ui/t5_ui.h"
#include "t5kbd.h"
#include "console.h"

static bool s_log_keys = true;

static int cmd_stats(int argc, char **argv)
{
    (void)argc; (void)argv;
    t5_ui_stats_t st;
    t5_ui_get_stats(&st);
    printf("STATS fps=%lu render_avg_us=%lu render_max_us=%lu kpx=%lu copy_us=%lu loop_max_ms=%lu "
           "int_free=%u int_min=%u psram_free=%u kbd=%d\n",
           (unsigned long)st.fps, (unsigned long)st.render_us_avg, (unsigned long)st.render_us_max,
           (unsigned long)st.render_kpx_avg, (unsigned long)st.copy_us_avg, (unsigned long)st.ui_loop_max_ms,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), t5kbd_present());
    return 0;
}

static lv_draw_buf_t *s_snap;
static void take_snap(void *arg)
{
    (void)arg;
    s_snap = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);
}

static int cmd_shot(int argc, char **argv)
{
    (void)argc; (void)argv;
    s_snap = NULL;
    if (t5_ui_sync(take_snap, NULL, 3000) != T5_OK || !s_snap) { printf("SHOT FAIL\n"); return 1; }
    int w = s_snap->header.w, h = s_snap->header.h, stride = s_snap->header.stride;
    printf("SHOT %d %d\n", w, h);
    unsigned char out[100];          /* 96 base64 chars + NUL */
    size_t olen;
    for (int y = 0; y < h; y++) {
        const uint8_t *row = s_snap->data + (size_t)y * stride;
        for (int x = 0; x < w * 2; x += 72) {            /* 72 bytes -> 96 base64 chars */
            int n = w * 2 - x < 72 ? w * 2 - x : 72;
            mbedtls_base64_encode(out, sizeof out, &olen, row + x, n);
            fwrite(out, 1, olen, stdout);
            fputc('\n', stdout);
        }
    }
    printf("SHOT END\n");
    fflush(stdout);
    lv_draw_buf_destroy(s_snap);
    s_snap = NULL;
    return 0;
}

static int cmd_keys(int argc, char **argv)
{
    (void)argc; (void)argv;
    s_log_keys = !s_log_keys;
    printf("key logging %s\n", s_log_keys ? "on" : "off");
    return 0;
}

static int cmd_kbd(int argc, char **argv) { (void)argc; (void)argv; t5kbd_debug(); return 0; }

static void key_hook(const t5kbd_event_t *ev, void *arg)
{
    (void)arg;
    if (!s_log_keys) return;
    printf("KEY %s code=0x%02X key=%lu mods=0x%02X\n", ev->down ? "down" : "up", ev->code, (unsigned long)ev->key, ev->mods);
}

void console_start(void)
{
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t cfg = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    cfg.prompt = "tab5desk> ";
    esp_console_dev_usb_serial_jtag_config_t dev = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    if (esp_console_new_repl_usb_serial_jtag(&dev, &cfg, &repl) != ESP_OK) { ESP_LOGE("console", "no REPL"); return; }
    const esp_console_cmd_t cmds[] = {
        { .command = "stats", .help = "frame rate and memory", .func = cmd_stats },
        { .command = "shot", .help = "screenshot as base64 RGB565", .func = cmd_shot },
        { .command = "kbd", .help = "keyboard bus debug", .func = cmd_kbd },
        { .command = "keys", .help = "toggle keyboard event logging", .func = cmd_keys },
    };
    for (size_t i = 0; i < sizeof cmds / sizeof cmds[0]; i++) esp_console_cmd_register(&cmds[i]);
    t5kbd_set_hook(key_hook, NULL);
    esp_console_start_repl(repl);
}
