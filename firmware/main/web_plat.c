// Web Sharing: a small web server on the Wi-Fi network and the hotspot. It serves a page with the
// live readings and charts of the ones the visitor ticks, the microSD card's files (browse and
// download; adding new files only when the Tab5 allows uploads, never changing or deleting any),
// and JSON for scripts: /api/metrics (every channel's latest reading and the system's state) and
// /api/history (a channel's recent samples). When the Tab5 shares the mesh (its own switch, off at
// first, since it shows where the node is): a Mesh page with the node, the phone's Bluetooth link,
// messages, nodes and a map from the card's tiles, fed by /api/mesh and /tiles/Z/X/Y. Off until the
// Web Sharing app starts it.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "esp_http_server.h"
#include "esp_heap_caps.h"
#include "esp_app_desc.h"
#include "esp_timer.h"
#include "t5desk/plat.h"
#include "t5desk/tsdb.h"
#include "t5desk/rec.h"
#include "t5desk/mesh.h"
#include "t5desk/maptile.h"

static httpd_handle_t s_srv;
static bool s_files, s_metrics, s_upload, s_mesh;
static volatile uint32_t s_requests;

/* ---- helpers ------------------------------------------------------------------------------ */
static void url_esc(char *out, size_t n, const char *s)
{
    size_t k = 0;
    for (; *s && k + 4 < n; s++) {
        unsigned char c = (unsigned char)*s;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("-_.~/", c)) out[k++] = (char)c;
        else k += (size_t)snprintf(out + k, n - k, "%%%02X", c);
    }
    out[k] = 0;
}
static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static bool url_dec(char *s)
{
    char *o = s;
    for (; *s; s++) {
        if (*s == '%' && hexv(s[1]) >= 0 && hexv(s[2]) >= 0) { *o++ = (char)(hexv(s[1]) * 16 + hexv(s[2])); s += 2; }
        else if (*s == '?') break;
        else *o++ = *s;
    }
    *o = 0;
    return true;
}
static void json_str(char *out, size_t n, const char *s)
{
    size_t k = 0;
    out[k++] = '"';
    for (; *s && k + 8 < n; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { out[k++] = '\\'; out[k++] = (char)c; }
        else if (c < 0x20) k += (size_t)snprintf(out + k, n - k, "\\u%04x", c);
        else out[k++] = (char)c;
    }
    out[k++] = '"';
    out[k] = 0;
}
static const char *mime(const char *path)
{
    const char *x = strrchr(path, '.');
    if (!x) return "application/octet-stream";
    static const char *const M[][2] = {
        { ".csv", "text/csv" }, { ".txt", "text/plain; charset=utf-8" }, { ".lua", "text/plain; charset=utf-8" },
        { ".json", "application/json" }, { ".html", "text/html" }, { ".gif", "image/gif" }, { ".bmp", "image/bmp" },
        { ".png", "image/png" }, { ".jpg", "image/jpeg" }, { ".jpeg", "image/jpeg" }, { ".wav", "audio/wav" },
        { ".mp3", "audio/mpeg" }, { ".avi", "video/x-msvideo" },
    };
    for (size_t i = 0; i < sizeof M / sizeof M[0]; i++) if (!strcasecmp(x, M[i][0])) return M[i][1];
    return "application/octet-stream";
}

#include "web_pages.h"

static esp_err_t refuse(httpd_req_t *r, const char *status, const char *msg);


/* ---- the pages: Home, Readings, Thermal, Files, each with the same header ------------------------ */
enum { PG_HOME, PG_READINGS, PG_FILES, PG_THERMAL, PG_MESH };
static void page(httpd_req_t *r, int which, const char *body)
{
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    static const char *const TITLE[] = { "Bench OS", "Bench OS \xc2\xb7 Readings", "Bench OS \xc2\xb7 microSD", "Bench OS \xc2\xb7 Thermal",
                                         "Bench OS \xc2\xb7 Mesh" };
    char b[160];
    snprintf(b, sizeof b, "<!doctype html><html><head><meta charset=utf-8><title>%s</title>", TITLE[which]);
    httpd_resp_sendstr_chunk(r, b);
    httpd_resp_sendstr_chunk(r, STYLE);
    httpd_resp_sendstr_chunk(r, "</head><body><header><b>Bench OS</b><nav>");
    snprintf(b, sizeof b, "<a href='/'%s>Home</a>", which == PG_HOME ? " class=on" : "");
    httpd_resp_sendstr_chunk(r, b);
    if (s_metrics) { snprintf(b, sizeof b, "<a href='/readings'%s>Readings</a>", which == PG_READINGS ? " class=on" : ""); httpd_resp_sendstr_chunk(r, b); }
    if (s_metrics) { snprintf(b, sizeof b, "<a href='/thermal'%s>Thermal</a>", which == PG_THERMAL ? " class=on" : ""); httpd_resp_sendstr_chunk(r, b); }
    if (s_mesh) { snprintf(b, sizeof b, "<a href='/mesh'%s>Mesh</a>", which == PG_MESH ? " class=on" : ""); httpd_resp_sendstr_chunk(r, b); }
    if (s_files) { snprintf(b, sizeof b, "<a href='/files/'%s>Files</a>", which == PG_FILES ? " class=on" : ""); httpd_resp_sendstr_chunk(r, b); }
    httpd_resp_sendstr_chunk(r, "</nav></header><main>");
    httpd_resp_sendstr_chunk(r, body);
    httpd_resp_sendstr_chunk(r, "</main></body></html>");
    httpd_resp_sendstr_chunk(r, NULL);
}
static esp_err_t h_index(httpd_req_t *r) { s_requests++; page(r, PG_HOME, HOME); return ESP_OK; }
static esp_err_t h_readings(httpd_req_t *r)
{
    s_requests++;
    if (!s_metrics) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "Readings aren't shared");
    page(r, PG_READINGS, READINGS);
    return ESP_OK;
}
static esp_err_t h_thermal_page(httpd_req_t *r)
{
    s_requests++;
    if (!s_metrics) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "Readings aren't shared");
    page(r, PG_THERMAL, THERMAL);
    return ESP_OK;
}

/* ---- the Mesh page, /api/mesh?v=VERSION and /tiles/Z/X/Y ------------------------------------------
 * /api/mesh: the node, the phone's link, channels, nodes and the last 50 messages. Asked with the
 * version it last saw, it answers only the small part that changes without one (the time, the
 * phone's link) and "same":true. No Access-Control header: other sites can't read the position. */
static esp_err_t h_mesh_page(httpd_req_t *r)
{
    s_requests++;
    if (!s_mesh) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "The mesh isn't shared");
    page(r, PG_MESH, MESH);
    return ESP_OK;
}
static void map_info(int *zmin, int *zmax, char *credit, size_t n)
{
    *zmin = *zmax = 0;
    credit[0] = 0;
    if (!plat_volume_present("/sd")) return;
    for (int z = 18; z >= 1; z--) {
        char p[48];
        snprintf(p, sizeof p, MAPS_DIR "/%d", z);
        struct stat st;
        if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) { if (!*zmax) *zmax = z; *zmin = z; }
    }
    FILE *f = fopen(MAPS_DIR "/credit.txt", "r");
    if (f) {
        if (fgets(credit, (int)n, f)) credit[strcspn(credit, "\r\n")] = 0;
        fclose(f);
    }
}
typedef struct { mesh_t m; char b[900], t[1500], n1[260], n2[64], n3[80]; } mesh_scratch_t;
static esp_err_t h_mesh(httpd_req_t *r)
{
    s_requests++;
    if (!s_mesh) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "The mesh isn't shared");
    char q[32], vv[16] = "";
    if (httpd_req_get_url_query_str(r, q, sizeof q) == ESP_OK) httpd_query_key_value(q, "v", vv, sizeof vv);
    mesh_scratch_t *s = heap_caps_malloc(sizeof *s, MALLOC_CAP_SPIRAM);
    if (!s) return httpd_resp_send_500(r);
    mesh_t *m = &s->m;
    mesh_lock();                                         /* a copy: a slow visitor never holds up the mesh */
    memcpy(m, mesh_get(), sizeof *m);
    uint32_t ver = mesh_version();
    mesh_unlock();
    plat_ble_status_t bs;
    plat_ble_bridge_status(&bs);
    httpd_resp_set_type(r, "application/json; charset=utf-8");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    static const char *const ST[] = { "none", "connecting", "ready" };
    json_str(s->n1, sizeof s->n1, m->status);
    json_str(s->n2, sizeof s->n2, m->firmware);
    snprintf(s->b, sizeof s->b, "{\"v\":%lu,\"now\":%lu,\"state\":\"%s\",\"status\":%s,\"firmware\":%s,\"my\":%lu,\"unit\":\"%s\",\"rx\":%lu,"
             "\"ble\":{\"on\":%s,\"ready\":%s,\"connected\":%s,\"to\":%lu,\"from\":%lu}",
             (unsigned long)ver, (unsigned long)plat_unix_time(), ST[m->state <= MESH_READY ? m->state : 0], s->n1, s->n2,
             (unsigned long)m->my_num, tsdb_temp_unit(), (unsigned long)m->rx_packets, bs.on ? "true" : "false",
             bs.ready ? "true" : "false", bs.connected ? "true" : "false", (unsigned long)bs.to_phone, (unsigned long)bs.from_phone);
    httpd_resp_sendstr_chunk(r, s->b);
    if (vv[0] && strtoul(vv, NULL, 10) == ver) {
        heap_caps_free(s);
        httpd_resp_sendstr_chunk(r, ",\"same\":true}");
        return httpd_resp_sendstr_chunk(r, NULL);
    }
    int zmin, zmax;
    map_info(&zmin, &zmax, s->t, sizeof s->t);
    json_str(s->n1, sizeof s->n1, s->t);
    snprintf(s->b, sizeof s->b, ",\"map\":{\"zmin\":%d,\"zmax\":%d,\"credit\":%s},\"channels\":[", zmin, zmax, s->n1);
    httpd_resp_sendstr_chunk(r, s->b);
    for (int i = 0, k = 0; i < m->nchannels; i++) {
        if (!m->channels[i].role) continue;
        json_str(s->n1, sizeof s->n1, mesh_channel_name(m, m->channels[i].index));
        snprintf(s->b, sizeof s->b, "%s{\"i\":%d,\"name\":%s}", k++ ? "," : "", m->channels[i].index, s->n1);
        httpd_resp_sendstr_chunk(r, s->b);
    }
    httpd_resp_sendstr_chunk(r, "],\"nodes\":[");
    for (int i = 0; i < m->nnodes; i++) {
        const mesh_node_t *x = &m->nodes[i];
        json_str(s->n1, sizeof s->n1, x->long_name);
        json_str(s->n2, sizeof s->n2, x->short_name);
        json_str(s->n3, sizeof s->n3, x->id);
        int k = snprintf(s->b, sizeof s->b, "%s{\"num\":%lu,\"id\":%s,\"long\":%s,\"short\":%s,\"hw\":%d,\"role\":%d,\"heard\":%lu,\"snr\":%.2f,\"hops\":%d",
                         i ? "," : "", (unsigned long)x->num, s->n3, s->n1, s->n2, x->hw_model, x->role, (unsigned long)x->last_heard,
                         (double)x->snr, x->hops);
        if (x->has_pos) k += snprintf(s->b + k, sizeof s->b - (size_t)k, ",\"pos\":[%ld,%ld,%ld,%lu,%d,%d,%d]", (long)x->lat_i, (long)x->lon_i,
                                      (long)x->alt, (unsigned long)x->pos_time, x->sats, x->fix_type, x->loc_source);
        else k += snprintf(s->b + k, sizeof s->b - (size_t)k, ",\"pos\":null");
        if (x->has_dev) k += snprintf(s->b + k, sizeof s->b - (size_t)k, ",\"dev\":[%d,%.3f,%.2f,%.2f,%lu]", x->battery, (double)x->voltage,
                                      (double)x->chan_util, (double)x->air_util, (unsigned long)x->uptime_s);
        else k += snprintf(s->b + k, sizeof s->b - (size_t)k, ",\"dev\":null");
        if (x->has_env) snprintf(s->b + k, sizeof s->b - (size_t)k, ",\"env\":[%.1f,%.1f,%.1f]}", (double)tsdb_temp(x->temp_c), (double)x->humidity,
                                 (double)x->pressure_hpa);
        else snprintf(s->b + k, sizeof s->b - (size_t)k, ",\"env\":null}");
        httpd_resp_sendstr_chunk(r, s->b);
    }
    httpd_resp_sendstr_chunk(r, "],\"msgs\":[");
    for (int i = m->nmsgs > 50 ? m->nmsgs - 50 : 0, k = 0; i < m->nmsgs; i++) {
        const mesh_msg_t *g = &m->msgs[i];
        snprintf(s->b, sizeof s->b, "%s{\"from\":%lu,\"to\":%lu,\"ch\":%d,\"t\":%lu,\"mine\":%s,\"ack\":%d,\"text\":", k++ ? "," : "",
                 (unsigned long)g->from, (unsigned long)g->to, g->channel, (unsigned long)g->time, g->mine ? "true" : "false", g->ack);
        httpd_resp_sendstr_chunk(r, s->b);
        json_str(s->t, sizeof s->t, g->text);
        httpd_resp_sendstr_chunk(r, s->t);
        httpd_resp_sendstr_chunk(r, "}");
    }
    heap_caps_free(s);
    httpd_resp_sendstr_chunk(r, "]}");
    return httpd_resp_sendstr_chunk(r, NULL);
}
/* a map tile from the card (the Mesh app's downloads). Named .png, but USGS sends JPEG: the type
 * comes from the first bytes. */
static esp_err_t h_tile(httpd_req_t *r)
{
    s_requests++;
    if (!s_mesh) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "The mesh isn't shared");
    int z, x, y;
    char tail;
    if (sscanf(r->uri, "/tiles/%d/%d/%d%c", &z, &x, &y, &tail) != 3 || z < 0 || z > 20 || x < 0 || y < 0 || x >= (1 << z) || y >= (1 << z))
        return refuse(r, "400 Bad Request", "Not a tile");
    if (!plat_volume_present("/sd")) return refuse(r, "404 Not Found", "");
    char path[64];
    snprintf(path, sizeof path, MAPS_DIR "/%d/%d/%d.png", z, x, y);
    FILE *f = fopen(path, "rb");
    if (!f) return refuse(r, "404 Not Found", "");        /* quietly: the map asks for tiles the card may not have */
    enum { CH = 16 * 1024 };
    unsigned char *buf = heap_caps_malloc(CH, MALLOC_CAP_SPIRAM);
    if (!buf) { fclose(f); return httpd_resp_send_500(r); }
    size_t k = fread(buf, 1, CH, f);
    httpd_resp_set_type(r, k > 2 && buf[0] == 0xFF && buf[1] == 0xD8 ? "image/jpeg" : "image/png");
    httpd_resp_set_hdr(r, "Cache-Control", "max-age=86400");
    esp_err_t e = ESP_OK;
    while (k > 0) {
        if ((e = httpd_resp_send_chunk(r, (const char *)buf, (ssize_t)k)) != ESP_OK) break;
        k = fread(buf, 1, CH, f);
    }
    fclose(f);
    heap_caps_free(buf);
    return e == ESP_OK ? httpd_resp_send_chunk(r, NULL, 0) : e;
}

/* ---- /api/thermal?fps=N : the thermal camera's newest picture, for the Thermal page ------------
 * Asking wakes the camera (it rests when nobody looks) and raises its rate to N full pictures a
 * second if it's slower (each picture is two of the sensor's half-frames). 32 x 24 temperatures,
 * turned the way the Tab5's Thermal Camera shows them, in the unit chosen there. */
static esp_err_t h_thermal(httpd_req_t *r)
{
    s_requests++;
    if (!s_metrics) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "Readings aren't shared");
    char q[48], fv[8] = "4";
    if (httpd_req_get_url_query_str(r, q, sizeof q) == ESP_OK) httpd_query_key_value(q, "fps", fv, sizeof fv);
    int fps = atoi(fv);
    if (fps < 1) fps = 1;
    if (fps > 8) fps = 8;
    bool limited = false;
    if (plat_thermal_rate(0, &limited) < fps * 2) plat_thermal_rate(fps * 2, &limited);
    float *px = heap_caps_malloc(PLAT_THERMAL_W * PLAT_THERMAL_H * sizeof(float), MALLOC_CAP_SPIRAM);
    if (!px) return httpd_resp_send_500(r);
    float ta = 0;
    uint32_t seq = plat_thermal_frame(px, &ta);
    httpd_resp_set_type(r, "application/json; charset=utf-8");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    char b[200];
    if (!seq) { heap_caps_free(px); return httpd_resp_sendstr(r, "{\"seq\":0}"); }
    bool mir = plat_setting_get("th_mirror", 1), flip = plat_setting_get("th_flip", 1);
    snprintf(b, sizeof b, "{\"seq\":%lu,\"w\":%d,\"h\":%d,\"unit\":\"%s\",\"ambient\":%.1f,\"fps\":%d,\"limited\":%s,\"px\":[",
             (unsigned long)seq, PLAT_THERMAL_W, PLAT_THERMAL_H, tsdb_temp_unit(), (double)tsdb_temp(ta),
             plat_thermal_rate(0, NULL) / 2, limited ? "true" : "false");
    httpd_resp_sendstr_chunk(r, b);
    char row[PLAT_THERMAL_W * 8 + 8];
    for (int y = 0; y < PLAT_THERMAL_H; y++) {
        int k = 0;
        for (int x = 0; x < PLAT_THERMAL_W; x++) {
            int sx = mir ? PLAT_THERMAL_W - 1 - x : x, sy = flip ? PLAT_THERMAL_H - 1 - y : y;
            k += snprintf(row + k, sizeof row - (size_t)k, "%s%.1f", y || x ? "," : "", (double)tsdb_temp(px[sy * PLAT_THERMAL_W + sx]));
        }
        httpd_resp_sendstr_chunk(r, row);
    }
    heap_caps_free(px);
    httpd_resp_sendstr_chunk(r, "]}");
    return httpd_resp_sendstr_chunk(r, NULL);
}

/* ---- /api/status: the home page's numbers --------------------------------------------------- */
static bool last_of(const char *id, float *v)
{
    int ch = tsdb_find(id);
    uint32_t t;
    return ch >= 0 && tsdb_last(ch, v, &t) && *v == *v;
}
static esp_err_t h_status(httpd_req_t *r)
{
    s_requests++;
    plat_usage_t u;
    plat_usage(&u);
    char b[640], ver[48], chip[80], clk[40] = "", ssid[80], hss[80];
    json_str(ver, sizeof ver, esp_app_get_description()->version);
    json_str(chip, sizeof chip, u.chip ? u.chip : "ESP32-P4");
    int y, mo, d, h, mi;
    if (plat_time_local(&y, &mo, &d, &h, &mi)) {
        char t[32];
        snprintf(t, sizeof t, "%04d-%02d-%02d %02d:%02d", y, mo, d, h, mi);
        json_str(clk, sizeof clk, t);
    } else snprintf(clk, sizeof clk, "null");
    httpd_resp_set_type(r, "application/json; charset=utf-8");
    snprintf(b, sizeof b, "{\"device\":\"Bench OS\",\"version\":%s,\"chip\":%s,\"uptime_s\":%lu,\"clock\":%s,\"cpu\":[%d,%d],"
             "\"internal_free\":%u,\"psram_free\":%u,\"psram_total\":%u,",
             ver, chip, (unsigned long)u.uptime_s, clk, u.cpu[0], u.cpu[1], (unsigned)u.int_free, (unsigned)u.ps_free, (unsigned)u.ps_total);
    httpd_resp_sendstr_chunk(r, b);
    float pct, v, ma;
    if (s_metrics && last_of("bat.pct", &pct) && last_of("bat.v", &v) && last_of("bat.ma", &ma))
        snprintf(b, sizeof b, "\"battery\":{\"pct\":%.1f,\"v\":%.3f,\"ma\":%.1f},", (double)pct, (double)v, (double)ma);
    else snprintf(b, sizeof b, "\"battery\":null,");
    httpd_resp_sendstr_chunk(r, b);
    uint64_t tot = 0, fr = 0;
    if (plat_volume_present("/sd") && plat_volume_space("/sd", &tot, &fr))
        snprintf(b, sizeof b, "\"card\":{\"total\":%llu,\"free\":%llu},", (unsigned long long)tot, (unsigned long long)fr);
    else snprintf(b, sizeof b, "\"card\":null,");
    httpd_resp_sendstr_chunk(r, b);
    tot = fr = 0;
    plat_volume_space("/data", &tot, &fr);
    plat_wifi_status_t ws;
    plat_wifi_status(&ws);
    plat_hotspot_t hs;
    plat_hotspot_status(&hs);
    memset(hs.pass, 0, sizeof hs.pass);                           /* never the password */
    json_str(ssid, sizeof ssid, ws.state == PW_CONNECTED ? ws.ssid : "");
    json_str(hss, sizeof hss, hs.ssid);
    int live = 0, n = tsdb_count();
    for (int i = 0; i < n; i++) { tsdb_info_t in; if (tsdb_info(i, &in) && in.live) live++; }
    snprintf(b, sizeof b, "\"data\":{\"total\":%llu,\"free\":%llu},\"wifi\":{\"ssid\":%s,\"ip\":\"%s\",\"rssi\":%d},"
             "\"hotspot\":{\"on\":%s,\"ssid\":%s,\"ip\":\"%s\",\"clients\":%d},"
             "\"share\":{\"files\":%s,\"upload\":%s,\"readings\":%s,\"mesh\":%s,\"requests\":%lu},\"sensors\":{\"live\":%d,\"total\":%d}}",
             (unsigned long long)tot, (unsigned long long)fr, ssid, ws.state == PW_CONNECTED ? ws.ip : "", ws.rssi,
             hs.up ? "true" : "false", hss, hs.ip, hs.clients,
             s_files ? "true" : "false", s_files && s_upload ? "true" : "false", s_metrics ? "true" : "false", s_mesh ? "true" : "false", (unsigned long)s_requests, live, n);
    httpd_resp_sendstr_chunk(r, b);
    return httpd_resp_sendstr_chunk(r, NULL);
}

/* ---- /api/ls?p=/FOLDER/ : a folder on the card, for the file browser --------------------------- */
static bool card_path(const char *rel, char *path, size_t n)
{
    if (rel[0] != '/' || strstr(rel, "/..") || strchr(rel, '\\')) return false;
    snprintf(path, n, "/sd%s", rel);
    size_t pl = strlen(path);
    if (pl > 4 && path[pl - 1] == '/') path[pl - 1] = 0;          /* /sd/logs/ -> /sd/logs (but keep /sd/) */
    return true;
}
static esp_err_t h_ls(httpd_req_t *r)
{
    s_requests++;
    if (!s_files) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "The card isn't shared");
    if (!plat_volume_present("/sd")) return refuse(r, "404 Not Found", "There's no card in the Tab5 (or it's in USB disk mode).");
    char q[300], rel[220] = "/", path[240];
    if (httpd_req_get_url_query_str(r, q, sizeof q) == ESP_OK) { httpd_query_key_value(q, "p", rel, sizeof rel); url_dec(rel); }
    if (!card_path(rel, path, sizeof path)) return refuse(r, "400 Bad Request", "That isn't a folder on the card.");
    DIR *d = opendir(path);
    if (!d) return refuse(r, "404 Not Found", "That folder isn't on the card.");
    httpd_resp_set_type(r, "application/json; charset=utf-8");
    uint64_t tot = 0, fr = 0;
    bool sp = plat_volume_space("/sd", &tot, &fr);
    char b[720], name[600], child[520];
    snprintf(b, sizeof b, "{\"upload\":%s,\"free\":", s_upload ? "true" : "false");
    httpd_resp_sendstr_chunk(r, b);
    if (sp) snprintf(b, sizeof b, "%llu,\"entries\":[", (unsigned long long)fr); else snprintf(b, sizeof b, "null,\"entries\":[");
    httpd_resp_sendstr_chunk(r, b);
    struct dirent *de;
    int k = 0;
    while ((de = readdir(d)) && k < 2000) {
        if (de->d_name[0] == '.') continue;
        snprintf(child, sizeof child, "%s/%s", path, de->d_name);
        struct stat cs;
        if (stat(child, &cs) != 0) continue;
        json_str(name, sizeof name, de->d_name);
        struct tm tm;                                             /* the card keeps local times: send the Tab5's own clock reading */
        char when[24] = "";
        time_t mt = cs.st_mtime;
        if (localtime_r(&mt, &tm) && tm.tm_year > 80) strftime(when, sizeof when, "%Y-%m-%d %H:%M", &tm);
        snprintf(b, sizeof b, "%s{\"name\":%s,\"dir\":%s,\"size\":%lld,\"mtime\":%lld,\"when\":\"%s\"}", k ? "," : "", name,
                 S_ISDIR(cs.st_mode) ? "true" : "false", S_ISDIR(cs.st_mode) ? 0LL : (long long)cs.st_size, (long long)cs.st_mtime, when);
        httpd_resp_sendstr_chunk(r, b);
        k++;
    }
    closedir(d);
    httpd_resp_sendstr_chunk(r, "]}");
    return httpd_resp_sendstr_chunk(r, NULL);
}

/* ---- /api/metrics, /api/history -------------------------------------------------------------- */
static esp_err_t h_metrics(httpd_req_t *r)
{
    s_requests++;
    if (!s_metrics) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "Readings aren't shared");
    plat_usage_t u;
    plat_usage(&u);
    char b[480], s1[80], s2[80], s3[40], s4[40];
    httpd_resp_set_type(r, "application/json; charset=utf-8");
    httpd_resp_set_hdr(r, "Access-Control-Allow-Origin", "*");
    snprintf(b, sizeof b, "{\"device\":\"Bench OS\",\"uptime_s\":%lu,\"cpu\":[%d,%d],\"internal_free\":%u,\"psram_free\":%u,\"channels\":[",
             (unsigned long)u.uptime_s, u.cpu[0], u.cpu[1], (unsigned)u.int_free, (unsigned)u.ps_free);
    httpd_resp_sendstr_chunk(r, b);
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    int n = tsdb_count();
    bool first = true;
    for (int i = 0; i < n; i++) {
        tsdb_info_t in;
        if (!tsdb_info(i, &in)) continue;
        float v;
        uint32_t t;
        bool have = tsdb_last(i, &v, &t);
        json_str(s1, sizeof s1, in.id); json_str(s2, sizeof s2, in.name); json_str(s3, sizeof s3, in.unit); json_str(s4, sizeof s4, in.source);
        char val[32] = "null", age[16] = "null";
        if (have && v == v) { snprintf(val, sizeof val, "%.*f", in.decimals + 1, (double)v); snprintf(age, sizeof age, "%lu", (unsigned long)(now - t)); }
        snprintf(b, sizeof b, "%s{\"id\":%s,\"name\":%s,\"unit\":%s,\"source\":%s,\"decimals\":%d,\"live\":%s,\"value\":%s,\"age_ms\":%s}",
                 first ? "" : ",", s1, s2, s3, s4, in.decimals, in.live ? "true" : "false", val, age);
        httpd_resp_sendstr_chunk(r, b);
        first = false;
    }
    httpd_resp_sendstr_chunk(r, "]}");
    return httpd_resp_sendstr_chunk(r, NULL);
}
static esp_err_t h_history(httpd_req_t *r)
{
    s_requests++;
    if (!s_metrics) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "Readings aren't shared");
    /* s: how far back it starts (seconds), to: how far back it ends (0, now), n: at most this many points */
    char q[128], id[40] = "", sv[12] = "600", tv[12] = "0", nv[8] = "400";
    if (httpd_req_get_url_query_str(r, q, sizeof q) == ESP_OK) {
        httpd_query_key_value(q, "ch", id, sizeof id);
        httpd_query_key_value(q, "s", sv, sizeof sv);
        httpd_query_key_value(q, "to", tv, sizeof tv);
        httpd_query_key_value(q, "n", nv, sizeof nv);
    }
    int ch = tsdb_find(id);
    if (ch < 0) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "No such channel (see /api/metrics for ids)");
    tsdb_touch(ch);                                   /* charted on a web page: a resting sensor (the thermal camera) wakes */
    int secs = atoi(sv), back = atoi(tv), maxp = atoi(nv);
    if (secs < 1) secs = 600;
    if (secs > 86400) secs = 86400;
    if (back < 0 || back >= secs) back = 0;
    if (maxp < 10) maxp = 10;
    if (maxp > 2000) maxp = 2000;
    tsdb_pt_t *pts = heap_caps_malloc((size_t)maxp * sizeof *pts, MALLOC_CAP_SPIRAM);
    if (!pts) return httpd_resp_send_500(r);
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000), from = now > (uint32_t)secs * 1000 ? now - (uint32_t)secs * 1000 : 0;
    uint32_t to = now > (uint32_t)back * 1000 ? now - (uint32_t)back * 1000 : 0;
    int n = tsdb_query(ch, from, to, maxp, pts);
    httpd_resp_set_type(r, "application/json; charset=utf-8");
    httpd_resp_set_hdr(r, "Access-Control-Allow-Origin", "*");
    char b[128], js[48];
    json_str(js, sizeof js, id);
    snprintf(b, sizeof b, "{\"id\":%s,\"seconds\":%d,\"points\":[", js, secs);
    httpd_resp_sendstr_chunk(r, b);
    for (int i = 0; i < n; i++) {
        snprintf(b, sizeof b, "%s[%ld,%.4g,%.4g,%.4g]", i ? "," : "", -(long)(now - pts[i].t), (double)pts[i].min, (double)pts[i].avg, (double)pts[i].max);
        httpd_resp_sendstr_chunk(r, b);
    }
    heap_caps_free(pts);
    httpd_resp_sendstr_chunk(r, "],\"columns\":[\"ms_ago\",\"min\",\"avg\",\"max\"]}");
    return httpd_resp_sendstr_chunk(r, NULL);
}

/* ---- /files/... : a file from the card, or the browser for a folder --------------------------------------------------------- */
static esp_err_t h_files(httpd_req_t *r)
{
    s_requests++;
    if (!s_files) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "The card isn't shared");
    char rel[200];
    snprintf(rel, sizeof rel, "%s", r->uri + strlen("/files"));
    url_dec(rel);
    if (!rel[0]) strcpy(rel, "/");
    if (!plat_volume_present("/sd")) {
        if (rel[strlen(rel) - 1] == '/') { page(r, PG_FILES, FILES_APP); return ESP_OK; }   /* it says there's no card */
        return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "No card in the Tab5");
    }
    if (strstr(rel, "/..") || strstr(rel, "\\")) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Bad path");
    char path[220];
    snprintf(path, sizeof path, "/sd%s", rel);
    size_t pl = strlen(path);
    if (pl > 4 && path[pl - 1] == '/') path[pl - 1] = 0;          /* /sd/logs/ -> /sd/logs (but keep /sd/) */
    struct stat st;
    if (stat(path, &st) != 0) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "Not found");
    if (S_ISREG(st.st_mode)) {
        FILE *f = fopen(path, "rb");
        if (!f) return httpd_resp_send_500(r);
        httpd_resp_set_type(r, mime(path));
        enum { CH = 16 * 1024 };
        char *buf = heap_caps_malloc(CH, MALLOC_CAP_SPIRAM);
        if (!buf) { fclose(f); return httpd_resp_send_500(r); }
        size_t k;
        esp_err_t e = ESP_OK;
        while ((k = fread(buf, 1, CH, f)) > 0) if ((e = httpd_resp_send_chunk(r, buf, (ssize_t)k)) != ESP_OK) break;
        fclose(f);
        heap_caps_free(buf);
        return e == ESP_OK ? httpd_resp_send_chunk(r, NULL, 0) : e;
    }
    if (!S_ISDIR(st.st_mode)) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "Not found");
    if (rel[strlen(rel) - 1] != '/') {                             /* a folder: its address ends in a slash */
        char loc[240];
        url_esc(loc, sizeof loc, rel);
        strlcat(loc, "/", sizeof loc);
        char full[260];
        snprintf(full, sizeof full, "/files%s", loc);
        httpd_resp_set_status(r, "301 Moved Permanently");
        httpd_resp_set_hdr(r, "Location", full);
        return httpd_resp_send(r, NULL, 0);
    }
    page(r, PG_FILES, FILES_APP);                                   /* the browser: it asks /api/ls for the folder */
    return ESP_OK;
}


static esp_err_t refuse(httpd_req_t *r, const char *status, const char *msg)
{
    httpd_resp_set_status(r, status);
    httpd_resp_set_type(r, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(r, msg);
}
/* ---- POST /api/delete?p=PATH : a file, or a folder and everything in it, when the Tab5 allows changes */
static int rm_tree(const char *path, int depth)
{
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    if (!S_ISDIR(st.st_mode)) return remove(path) == 0 ? 1 : -1;
    if (depth > 12) return -1;
    DIR *d = opendir(path);
    if (!d) return -1;
    int n = 0;
    struct dirent *de;
    char child[300];
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        snprintf(child, sizeof child, "%s/%s", path, de->d_name);
        int k = rm_tree(child, depth + 1);
        if (k < 0) { closedir(d); return -1; }
        n += k;
    }
    closedir(d);
    return rmdir(path) == 0 ? n + 1 : -1;
}
static bool visitor_sent(httpd_req_t *r)          /* our own page's request: a form on another site can't add this header */
{
    return httpd_req_get_hdr_value_len(r, "X-Bench") > 0;
}
static esp_err_t h_delete(httpd_req_t *r)
{
    s_requests++;
    if (!s_files || !s_upload) return refuse(r, "403 Forbidden", "Changing the card is turned off (Web Sharing, on the Tab5).");
    if (!visitor_sent(r)) return refuse(r, "403 Forbidden", "Use the Files page to delete.");
    if (!plat_volume_present("/sd")) return refuse(r, "404 Not Found", "No card in the Tab5.");
    char q[300], rel[220] = "", path[240];
    if (httpd_req_get_url_query_str(r, q, sizeof q) == ESP_OK) { httpd_query_key_value(q, "p", rel, sizeof rel); url_dec(rel); }
    size_t rl = strlen(rel);
    while (rl > 1 && rel[rl - 1] == '/') rel[--rl] = 0;           /* a folder's trailing slash */
    if (rl < 2 || strstr(rel, "//") || !card_path(rel, path, sizeof path)) return refuse(r, "400 Bad Request", "That can't be deleted.");
    for (const char *c = rel + 1; *c; c++)
        if ((c[0] == '.' || c[0] == ' ') && (c[1] == '/' || !c[1])) return refuse(r, "400 Bad Request", "That can't be deleted.");
    if (!strncasecmp(rel, "/apps", 5) && (rel[5] == '/' || !rel[5]))
        return refuse(r, "403 Forbidden", "Apps can't be deleted from here: use USB disk mode or a card reader.");
    rec_status_t rs;
    rec_status(&rs);
    char rp[140];
    snprintf(rp, sizeof rp, "%s/", rs.path);
    if (rs.active && !strncasecmp(rp, path, strlen(path)) && (rp[strlen(path)] == '/'))
        return refuse(r, "409 Conflict", "The Data Logger is writing there. Stop logging first.");
    int n = rm_tree(path, 0);
    if (n < 0) return refuse(r, "500 Internal Server Error", "Not everything could be deleted (a file may be open).");
    char b[48];
    snprintf(b, sizeof b, "OK %d", n);
    return httpd_resp_sendstr(r, b);
}

/* ---- POST /upload/PATH : a new file on the card, when the Tab5 allows it ------------------------- */
static esp_err_t h_upload(httpd_req_t *r)
{
    s_requests++;
    if (!s_files || !s_upload) return refuse(r, "403 Forbidden", "Uploads are turned off (Web Sharing, on the Tab5).");
    if (!visitor_sent(r)) return refuse(r, "403 Forbidden", "Use the Files page to upload.");
    if (!plat_volume_present("/sd")) return refuse(r, "404 Not Found", "No card in the Tab5.");
    char rel[200];
    snprintf(rel, sizeof rel, "%s", r->uri + strlen("/upload"));
    url_dec(rel);
    const char *name = strrchr(rel, '/');
    if (rel[0] != '/' || !name || !name[1] || name[1] == '.' || strstr(rel, "/..") || strchr(rel, '\\') || strchr(rel, ':'))
        return refuse(r, "400 Bad Request", "That name can't be used.");
    /* FAT reads "//", and a name ending in dots or spaces, the same as the plain name: none of those, so
     * every path has one spelling (and the apps folder can't be reached another way) */
    if (strstr(rel, "//")) return refuse(r, "400 Bad Request", "That name can't be used.");
    for (const char *c = rel + 1; *c; c++)
        if ((c[0] == '.' || c[0] == ' ') && (c[1] == '/' || !c[1])) return refuse(r, "400 Bad Request", "That name can't be used.");
    if (!strncasecmp(rel, "/apps/", 6))                            /* apps run with full access: none from the network (FAT ignores case) */
        return refuse(r, "403 Forbidden", "Apps can't be uploaded: copy them onto the card with USB disk mode or a card reader.");
    char path[220], dir[220];
    snprintf(path, sizeof path, "/sd%s", rel);
    snprintf(dir, sizeof dir, "%.*s", (int)(strrchr(path, '/') - path), path);
    struct stat st;
    if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) return refuse(r, "404 Not Found", "That folder isn't on the card.");
    if (stat(path, &st) == 0) return refuse(r, "409 Conflict", "A file with that name is already there.");
    uint64_t total, free_b;
    if (plat_volume_space("/sd", &total, &free_b) && (uint64_t)r->content_len + 262144 > free_b) return refuse(r, "507 Insufficient Storage", "The card is too full.");
    char part[232];
    snprintf(part, sizeof part, "%s.part", path);                  /* renamed once it's all there */
    FILE *f = fopen(part, "wb");
    enum { CH = 16 * 1024 };
    char *buf = heap_caps_malloc(CH, MALLOC_CAP_SPIRAM);
    if (!f || !buf) { if (f) { fclose(f); remove(part); } heap_caps_free(buf); return refuse(r, "500 Internal Server Error", "The file couldn't be made."); }
    size_t left = r->content_len;
    int timeouts = 0;
    bool ok = true;
    while (left > 0) {
        int k = httpd_req_recv(r, buf, left < CH ? left : CH);
        if (k == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 5) continue;
        if (k <= 0 || fwrite(buf, 1, (size_t)k, f) != (size_t)k) { ok = false; break; }
        timeouts = 0;
        left -= (size_t)k;
    }
    heap_caps_free(buf);
    if (fclose(f) != 0) ok = false;
    if (!ok || rename(part, path) != 0) { remove(part); return refuse(r, "500 Internal Server Error", "The upload didn't finish."); }
    return httpd_resp_sendstr(r, "OK");
}

/* ---- control --------------------------------------------------------------------------------- */
bool plat_web_start(bool files, bool metrics, char *err, size_t n)
{
    s_files = files;
    s_metrics = metrics;
    if (s_srv) return true;
    plat_wifi_status_t ws;
    plat_wifi_status(&ws);
    plat_hotspot_t hs;
    plat_hotspot_status(&hs);
    memset(hs.pass, 0, sizeof hs.pass);
    if (ws.state != PW_CONNECTED && !hs.on) { snprintf(err, n, "Join a Wi-Fi network (the Network control panel), or share on the Tab5's own network."); return false; }
    httpd_config_t c = HTTPD_DEFAULT_CONFIG();       /* every interface: the joined network and the hotspot */
    c.uri_match_fn = httpd_uri_match_wildcard;
    c.max_open_sockets = 4;
    c.max_uri_handlers = 16;
    c.lru_purge_enable = true;
    c.stack_size = 6144;
    c.core_id = 0;
    c.task_priority = 3;
    if (httpd_start(&s_srv, &c) != ESP_OK) { s_srv = NULL; snprintf(err, n, "The web server couldn't start."); return false; }
    static const httpd_uri_t U[] = {
        { .uri = "/", .method = HTTP_GET, .handler = h_index },
        { .uri = "/readings", .method = HTTP_GET, .handler = h_readings },
        { .uri = "/api/status", .method = HTTP_GET, .handler = h_status },
        { .uri = "/api/ls", .method = HTTP_GET, .handler = h_ls },
        { .uri = "/thermal", .method = HTTP_GET, .handler = h_thermal_page },
        { .uri = "/api/thermal", .method = HTTP_GET, .handler = h_thermal },
        { .uri = "/api/metrics", .method = HTTP_GET, .handler = h_metrics },
        { .uri = "/api/history", .method = HTTP_GET, .handler = h_history },
        { .uri = "/files*", .method = HTTP_GET, .handler = h_files },
        { .uri = "/upload*", .method = HTTP_POST, .handler = h_upload },
        { .uri = "/api/delete", .method = HTTP_POST, .handler = h_delete },
        { .uri = "/mesh", .method = HTTP_GET, .handler = h_mesh_page },
        { .uri = "/api/mesh", .method = HTTP_GET, .handler = h_mesh },
        { .uri = "/tiles/*", .method = HTTP_GET, .handler = h_tile },
    };
    for (size_t i = 0; i < sizeof U / sizeof U[0]; i++) httpd_register_uri_handler(s_srv, &U[i]);
    return true;
}
void plat_web_allow_upload(bool on) { s_upload = on; }
void plat_web_allow_mesh(bool on) { s_mesh = on; }
void plat_web_stop(void)
{
    if (s_srv) httpd_stop(s_srv);
    s_srv = NULL;
}
void plat_web_status(plat_web_status_t *s)
{
    memset(s, 0, sizeof *s);
    s->running = s_srv != NULL;
    s->files = s_files;
    s->metrics = s_metrics;
    s->requests = s_requests;
    plat_wifi_status_t ws;
    plat_wifi_status(&ws);
    if (ws.state == PW_CONNECTED) snprintf(s->ip, sizeof s->ip, "%s", ws.ip);
    plat_hotspot_t hs;
    plat_hotspot_status(&hs);
    memset(hs.pass, 0, sizeof hs.pass);
    snprintf(s->hotspot_ip, sizeof s->hotspot_ip, "%s", hs.ip);
}
