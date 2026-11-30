// Map downloads for the Mesh app: fetches USGS Topo tiles (public domain) for a few areas onto the
// microSD card, in the layout the map reads (maps/usgs-topo/z/x/y.png). One task, one HTTPS
// connection kept open, a pause between tiles, tiles already on the card skipped, so a stopped
// download picks up where it left off.
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "t5desk/maptile.h"
#include "t5desk/plat.h"

#define MAX_AREAS 4
#define PAUSE_MS 250

static map_area_t s_areas[MAX_AREAS];
static int s_nareas;
static volatile bool s_cancel;
static plat_map_status_t s_st;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static FILE *s_out;
static uint32_t s_tile_bytes;

static void mkdirs(const char *path)          /* every folder on the way to a file */
{
    char b[200];
    snprintf(b, sizeof b, "%s", path);
    for (char *p = b + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(b, 0775); *p = '/'; }
}
static esp_err_t on_http(esp_http_client_event_t *e)
{
    if (e->event_id == HTTP_EVENT_ON_DATA && s_out && esp_http_client_get_status_code(e->client) == 200) {
        if (fwrite(e->data, 1, (size_t)e->data_len, s_out) != (size_t)e->data_len) return ESP_FAIL;
        s_tile_bytes += (uint32_t)e->data_len;
    }
    return ESP_OK;
}
static void set_error(const char *m)
{
    taskENTER_CRITICAL(&s_mux);
    snprintf(s_st.error, sizeof s_st.error, "%s", m);
    taskEXIT_CRITICAL(&s_mux);
}
/* one tile: 1 fetched, 0 on the card already, 2 no map there, -1 failed */
static int fetch(esp_http_client_handle_t c, int z, int x, int y)
{
    char path[96], part[112], url[160];
    snprintf(path, sizeof path, MAPS_DIR "/%d/%d/%d.png", z, x, y);
    struct stat st;
    if (stat(path, &st) == 0 && st.st_size > 0) return 0;
    snprintf(part, sizeof part, "%s.part", path);
    mkdirs(part);
    s_out = fopen(part, "wb");
    if (!s_out) { set_error("Can't write to the card."); return -1; }
    s_tile_bytes = 0;
    snprintf(url, sizeof url, MAPS_URL, z, y, x);
    esp_http_client_set_url(c, url);
    esp_err_t e = esp_http_client_perform(c);
    int code = esp_http_client_get_status_code(c);
    fclose(s_out);
    s_out = NULL;
    if (e == ESP_OK && code == 200 && s_tile_bytes > 0) {
        remove(path);
        if (rename(part, path) == 0) {
            taskENTER_CRITICAL(&s_mux);
            s_st.bytes += s_tile_bytes;
            taskEXIT_CRITICAL(&s_mux);
            return 1;
        }
    }
    remove(part);
    if (e == ESP_OK && code == 404) return 2;  /* no map there (outside the US, open sea) */
    char m[80];
    if (e != ESP_OK) snprintf(m, sizeof m, "The map server didn't answer (%s).", esp_err_to_name(e));
    else snprintf(m, sizeof m, "The map server said %d.", code);
    set_error(m);
    return -1;
}
static void dl_task(void *arg)
{
    (void)arg;
    esp_http_client_config_t cfg = {
        .url = "https://basemap.nationalmap.gov/",
        .crt_bundle_attach = esp_crt_bundle_attach,
        .event_handler = on_http,
        .keep_alive_enable = true,
        .timeout_ms = 15000,
        .user_agent = "BenchOS-maps/0.1 (personal offline map)",
        .buffer_size = 4096,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) { set_error("Not enough memory for the download."); goto done; }
    mkdirs(MAPS_DIR "/credit.txt");
    FILE *f = fopen(MAPS_DIR "/credit.txt", "w");
    if (f) { fputs(MAPS_CREDIT "\n", f); fclose(f); }
    int fails = 0;
    for (int a = 0; a < s_nareas && !s_cancel; a++) {
        for (int z = s_areas[a].zmin; z <= s_areas[a].zmax && !s_cancel; z++) {
            int x1, y1, x2, y2;
            map_area_range(&s_areas[a], z, &x1, &y1, &x2, &y2);
            for (int x = x1; x <= x2 && !s_cancel; x++)
                for (int y = y1; y <= y2 && !s_cancel; y++) {
                    int r = fetch(c, z, x, y);
                    taskENTER_CRITICAL(&s_mux);
                    s_st.done++;
                    if (r == 1) s_st.fetched++; else if (r == 2) s_st.blank++; else if (r == 0) s_st.skipped++; else s_st.failed++;
                    taskEXIT_CRITICAL(&s_mux);
                    if (r < 0 && ++fails >= 8 && s_st.fetched == 0) { s_cancel = true; break; }   /* not getting anywhere */
                    if (r != 0) vTaskDelay(pdMS_TO_TICKS(PAUSE_MS));             /* polite to the server */
                }
        }
    }
    esp_http_client_cleanup(c);
done:
    taskENTER_CRITICAL(&s_mux);
    s_st.running = false;
    s_st.finished = true;
    s_st.canceled = s_cancel;
    taskEXIT_CRITICAL(&s_mux);
    vTaskDelete(NULL);
}

bool plat_maps_download(const map_area_t *areas, int n, char *err, size_t en)
{
    if (s_st.running) { snprintf(err, en, "A download is already running."); return false; }
    plat_wifi_status_t ws;
    plat_wifi_status(&ws);
    if (ws.state != PW_CONNECTED) { snprintf(err, en, "Join a Wi-Fi network first (the Network control panel)."); return false; }
    if (!plat_volume_present("/sd")) { snprintf(err, en, "Put a microSD card in the Tab5 first."); return false; }
    uint32_t total = 0;
    for (int i = 0; i < n; i++) total += map_area_tiles(&areas[i]);
    if (total > MAPS_MAX_TILES) { snprintf(err, en, "That's %lu tiles, more than %d at once.", (unsigned long)total, MAPS_MAX_TILES); return false; }
    s_nareas = n > MAX_AREAS ? MAX_AREAS : n;
    memcpy(s_areas, areas, sizeof areas[0] * (size_t)s_nareas);
    memset(&s_st, 0, sizeof s_st);
    s_st.total = total;
    s_st.running = true;
    s_cancel = false;
    /* internal stack (TLS), core 0, below the UI and sensors */
    if (xTaskCreatePinnedToCore(dl_task, "mapdl", 8192, NULL, 3, NULL, 0) != pdPASS) {
        s_st.running = false;
        snprintf(err, en, "Not enough memory for the download.");
        return false;
    }
    return true;
}
void plat_maps_cancel(void) { s_cancel = true; }
void plat_maps_status(plat_map_status_t *s)
{
    taskENTER_CRITICAL(&s_mux);
    *s = s_st;
    taskEXIT_CRITICAL(&s_mux);
}
