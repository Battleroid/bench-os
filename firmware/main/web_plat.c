// Web Sharing: a small web server on the Wi-Fi network and the hotspot. It serves a page with the
// live readings and charts of the ones the visitor ticks, the microSD card's files (browse and
// download; adding new files only when the Tab5 allows uploads, never changing or deleting any),
// and JSON for scripts: /api/metrics (every channel's latest reading and the system's state) and
// /api/history (a channel's recent samples). Off until the Web Sharing app starts it.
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

static httpd_handle_t s_srv;
static bool s_files, s_metrics, s_upload;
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


/* ---- the pages: Home, Readings, Files, each with the same header ------------------------------ */
enum { PG_HOME, PG_READINGS, PG_FILES };
static void page(httpd_req_t *r, int which, const char *body)
{
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    static const char *const TITLE[] = { "Bench OS", "Bench OS \xc2\xb7 Readings", "Bench OS \xc2\xb7 microSD" };
    char b[160];
    snprintf(b, sizeof b, "<!doctype html><html><head><meta charset=utf-8><title>%s</title>", TITLE[which]);
    httpd_resp_sendstr_chunk(r, b);
    httpd_resp_sendstr_chunk(r, STYLE);
    httpd_resp_sendstr_chunk(r, "</head><body><header><b>Bench OS</b><nav>");
    snprintf(b, sizeof b, "<a href='/'%s>Home</a>", which == PG_HOME ? " class=on" : "");
    httpd_resp_sendstr_chunk(r, b);
    if (s_metrics) { snprintf(b, sizeof b, "<a href='/readings'%s>Readings</a>", which == PG_READINGS ? " class=on" : ""); httpd_resp_sendstr_chunk(r, b); }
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
             "\"share\":{\"files\":%s,\"upload\":%s,\"readings\":%s,\"requests\":%lu},\"sensors\":{\"live\":%d,\"total\":%d}}",
             (unsigned long long)tot, (unsigned long long)fr, ssid, ws.state == PW_CONNECTED ? ws.ip : "", ws.rssi,
             hs.up ? "true" : "false", hss, hs.ip, hs.clients,
             s_files ? "true" : "false", s_files && s_upload ? "true" : "false", s_metrics ? "true" : "false", (unsigned long)s_requests, live, n);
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
    char q[96], id[40] = "", sv[12] = "600";
    if (httpd_req_get_url_query_str(r, q, sizeof q) == ESP_OK) {
        httpd_query_key_value(q, "ch", id, sizeof id);
        httpd_query_key_value(q, "s", sv, sizeof sv);
    }
    int ch = tsdb_find(id);
    if (ch < 0) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "No such channel (see /api/metrics for ids)");
    int secs = atoi(sv);
    if (secs < 1) secs = 600;
    if (secs > 86400) secs = 86400;
    enum { MAXP = 400 };
    tsdb_pt_t *pts = heap_caps_malloc(MAXP * sizeof *pts, MALLOC_CAP_SPIRAM);
    if (!pts) return httpd_resp_send_500(r);
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000), from = now > (uint32_t)secs * 1000 ? now - (uint32_t)secs * 1000 : 0;
    int n = tsdb_query(ch, from, now, MAXP, pts);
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
/* ---- POST /upload/PATH : a new file on the card, when the Tab5 allows it ------------------------- */
static esp_err_t h_upload(httpd_req_t *r)
{
    s_requests++;
    if (!s_files || !s_upload) return refuse(r, "403 Forbidden", "Uploads are turned off (Web Sharing, on the Tab5).");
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
    c.max_uri_handlers = 12;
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
        { .uri = "/api/metrics", .method = HTTP_GET, .handler = h_metrics },
        { .uri = "/api/history", .method = HTTP_GET, .handler = h_history },
        { .uri = "/files*", .method = HTTP_GET, .handler = h_files },
        { .uri = "/upload*", .method = HTTP_POST, .handler = h_upload },
    };
    for (size_t i = 0; i < sizeof U / sizeof U[0]; i++) httpd_register_uri_handler(s_srv, &U[i]);
    return true;
}
void plat_web_allow_upload(bool on) { s_upload = on; }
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
