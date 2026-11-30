// Web Sharing: a small read-only web server on the Wi-Fi network. It serves a page with the live
// readings, the microSD card's files (browse and download, never change), and JSON for scripts:
// /api/metrics (every channel's latest reading and the system's state) and /api/history (a
// channel's recent samples). Off until the Web Sharing app starts it.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <string.h>
#include <sys/stat.h>
#include "esp_http_server.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "t5desk/plat.h"
#include "t5desk/tsdb.h"

static httpd_handle_t s_srv;
static bool s_files, s_metrics;
static volatile uint32_t s_requests;

/* ---- helpers ------------------------------------------------------------------------------ */
static void html_esc(httpd_req_t *r, const char *s)
{
    char b[64];
    int n = 0;
    for (; *s; s++) {
        const char *e = *s == '<' ? "&lt;" : *s == '>' ? "&gt;" : *s == '&' ? "&amp;" : *s == '"' ? "&quot;" : NULL;
        if (n > (int)sizeof b - 8) { httpd_resp_send_chunk(r, b, n); n = 0; }
        if (e) { size_t k = strlen(e); memcpy(b + n, e, k); n += (int)k; }
        else b[n++] = *s;
    }
    if (n) httpd_resp_send_chunk(r, b, n);
}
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

static const char STYLE[] =
    "<meta name=viewport content='width=device-width,initial-scale=1'><style>"
    "body{font:15px/1.4 system-ui,sans-serif;margin:0;background:#dcdcdc;color:#111}"
    "header{background:#eee;border-bottom:1px solid #888;padding:10px 16px;font-weight:700}"
    "main{padding:12px 16px;max-width:900px}table{border-collapse:collapse;width:100%;background:#fff;border:1px solid #888}"
    "td,th{padding:5px 8px;border-bottom:1px solid #ddd;text-align:left}th{background:#eee}"
    "td.v{font-variant-numeric:tabular-nums;text-align:right}a{color:#1f3fd6}.dim{color:#666}</style>";

/* ---- / : the readings, refreshed every two seconds ------------------------------------------ */
static esp_err_t h_index(httpd_req_t *r)
{
    s_requests++;
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_sendstr_chunk(r, "<!doctype html><html><head><meta charset=utf-8><title>Bench OS</title>");
    httpd_resp_sendstr_chunk(r, STYLE);
    httpd_resp_sendstr_chunk(r, "</head><body><header>Bench OS &middot; Web Sharing</header><main>");
    if (s_files) httpd_resp_sendstr_chunk(r, "<p><a href='/files/'>Browse the microSD card</a></p>");
    if (s_metrics) {
        httpd_resp_sendstr_chunk(r,
            "<p class=dim id=sys></p><table><thead><tr><th>Reading<th>Value<th>Unit<th>Source</tr></thead><tbody id=t></tbody></table>"
            "<p class=dim>For scripts: <a href='/api/metrics'>/api/metrics</a> and /api/history?ch=ID&amp;s=SECONDS</p>"
            "<script>function e(s){return String(s).replace(/[&<>\"]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','\"':'&quot;'}[c]))}"
            "async function f(){try{const m=await(await fetch('/api/metrics')).json();"
            "document.getElementById('sys').textContent='Up '+Math.floor(m.uptime_s/60)+' min \\u00b7 CPU '+m.cpu.join('% / ')+'% \\u00b7 PSRAM free '+(m.psram_free/1048576).toFixed(1)+' MB';"
            "document.getElementById('t').innerHTML=m.channels.map(c=>'<tr><td>'+e(c.name)+' <span class=dim>'+e(c.id)+'</span><td class=v>'+"
            "(c.value===null?'--':Number(c.value).toFixed(c.decimals))+'<td>'+e(c.unit)+'<td class=dim>'+e(c.source)+(c.live?'':' (gone)')).join('')}catch(x){}}"
            "f();setInterval(f,2000)</script>");
    }
    if (!s_files && !s_metrics) httpd_resp_sendstr_chunk(r, "<p>Nothing is shared.</p>");
    httpd_resp_sendstr_chunk(r, "</main></body></html>");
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

/* ---- /files/... : the card, read only --------------------------------------------------------- */
static esp_err_t h_files(httpd_req_t *r)
{
    s_requests++;
    if (!s_files) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "The card isn't shared");
    if (!plat_volume_present("/sd")) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "No card in the Tab5");
    char rel[200];
    snprintf(rel, sizeof rel, "%s", r->uri + strlen("/files"));
    url_dec(rel);
    if (!rel[0]) strcpy(rel, "/");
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
    DIR *d = opendir(path);
    if (!d) return httpd_resp_send_500(r);
    if (rel[strlen(rel) - 1] != '/') {                             /* a folder: its links need the slash */
        char loc[240];
        url_esc(loc, sizeof loc, rel);
        strlcat(loc, "/", sizeof loc);
        char full[260];
        snprintf(full, sizeof full, "/files%s", loc);
        closedir(d);
        httpd_resp_set_status(r, "301 Moved Permanently");
        httpd_resp_set_hdr(r, "Location", full);
        return httpd_resp_send(r, NULL, 0);
    }
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_sendstr_chunk(r, "<!doctype html><html><head><meta charset=utf-8><title>microSD</title>");
    httpd_resp_sendstr_chunk(r, STYLE);
    httpd_resp_sendstr_chunk(r, "</head><body><header><a href='/'>Bench OS</a> &middot; microSD");
    html_esc(r, rel);
    httpd_resp_sendstr_chunk(r, "</header><main><table><thead><tr><th>Name<th>Size</tr></thead><tbody>");
    if (strcmp(rel, "/")) httpd_resp_sendstr_chunk(r, "<tr><td><a href='../'>Up one folder</a><td></tr>");
    struct dirent *de;
    char line[512], href[300], child[480];
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.') continue;
        snprintf(child, sizeof child, "%s/%s", path, de->d_name);
        struct stat cs;
        bool dir = stat(child, &cs) == 0 && S_ISDIR(cs.st_mode);
        url_esc(href, sizeof href, de->d_name);
        snprintf(line, sizeof line, "<tr><td><a href='%s%s'>", href, dir ? "/" : "");
        httpd_resp_sendstr_chunk(r, line);
        html_esc(r, de->d_name);
        if (dir) snprintf(line, sizeof line, "/</a><td class=dim>folder</tr>");
        else if (cs.st_size >= 1048576) snprintf(line, sizeof line, "</a><td class=v>%.1f MB</tr>", cs.st_size / 1048576.0);
        else snprintf(line, sizeof line, "</a><td class=v>%ld K</tr>", (long)((cs.st_size + 1023) / 1024));
        httpd_resp_sendstr_chunk(r, line);
    }
    closedir(d);
    httpd_resp_sendstr_chunk(r, "</tbody></table></main></body></html>");
    return httpd_resp_sendstr_chunk(r, NULL);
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
    c.lru_purge_enable = true;
    c.stack_size = 6144;
    c.core_id = 0;
    c.task_priority = 3;
    if (httpd_start(&s_srv, &c) != ESP_OK) { s_srv = NULL; snprintf(err, n, "The web server couldn't start."); return false; }
    static const httpd_uri_t U[] = {
        { .uri = "/", .method = HTTP_GET, .handler = h_index },
        { .uri = "/api/metrics", .method = HTTP_GET, .handler = h_metrics },
        { .uri = "/api/history", .method = HTTP_GET, .handler = h_history },
        { .uri = "/files*", .method = HTTP_GET, .handler = h_files },
    };
    for (size_t i = 0; i < sizeof U / sizeof U[0]; i++) httpd_register_uri_handler(s_srv, &U[i]);
    return true;
}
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
