// Data recorder: tsdb channels to CSV files (see rec.h). Rows gather in an 8 KB buffer that goes to
// the file (and is synced) every 10 s or at 6 KB, so a log can run for days: memory use stays flat.
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "lvgl.h"
#include "t5desk/plat.h"
#include "t5desk/rec.h"

#define BUF_N 8192
#define FLUSH_AT 6144
#define FLUSH_MS 10000

static struct {
    FILE *f;
    int ch[REC_MAX_CH], n;
    lv_timer_t *timer;
    char *buf;                 /* BUF_N bytes, PSRAM, while recording */
    size_t len;
    uint32_t last_flush;
    time_t t0;                 /* wall clock at the start */
    rec_status_t st;
    void (*on_change[4])(void);
} R;

static void changed(void) { for (int i = 0; i < 4; i++) if (R.on_change[i]) R.on_change[i](); }
void rec_on_change(void (*fn)(void))
{
    for (int i = 0; i < 4; i++) if (R.on_change[i] == fn) return;
    for (int i = 0; i < 4; i++) if (!R.on_change[i]) { R.on_change[i] = fn; return; }
}
void rec_off_change(void (*fn)(void)) { for (int i = 0; i < 4; i++) if (R.on_change[i] == fn) R.on_change[i] = NULL; }
bool rec_active(void) { return R.f != NULL; }
void rec_status(rec_status_t *out) { *out = R.st; }

/* CSV cell: quote when it holds a comma, quote or newline */
static void put_cell(const char *s)
{
    bool q = strpbrk(s, ",\"\n") != NULL;
    size_t room = BUF_N - R.len;
    int w = 0;
    if (!q) w = snprintf(R.buf + R.len, room, "%s", s);
    else {
        char tmp[96];
        size_t k = 0;
        tmp[k++] = '"';
        for (const char *p = s; *p && k < sizeof tmp - 3; p++) { if (*p == '"') tmp[k++] = '"'; tmp[k++] = *p; }
        tmp[k++] = '"';
        tmp[k] = 0;
        w = snprintf(R.buf + R.len, room, "%s", tmp);
    }
    if (w > 0 && (size_t)w < room) R.len += w;
}
static void put(const char *s) { size_t n = strlen(s); if (R.len + n < BUF_N) { memcpy(R.buf + R.len, s, n); R.len += n; } }

static bool flush(void)
{
    if (!R.f || !R.len) return true;
    size_t w = fwrite(R.buf, 1, R.len, R.f);
    /* fflush hands the rows to the filesystem; fsync makes the card's directory record the new
     * length too, so a log survives the power going (a flat battery days in) up to this flush */
    bool ok = w == R.len && fflush(R.f) == 0 && fsync(fileno(R.f)) == 0;
    R.st.bytes += w;
    R.len = 0;
    R.last_flush = plat_ms();
    return ok;
}

static void finish(const char *error)
{
    if (!R.f) return;
    flush();
    fclose(R.f);
    R.f = NULL;
    if (R.timer) { lv_timer_delete(R.timer); R.timer = NULL; }
    R.st.active = false;
    snprintf(R.st.error, sizeof R.st.error, "%s", error ? error : "");
    plat_sound(error ? "alert" : "click");
    changed();
}

static bool clock_set(void) { return time(NULL) > 1700000000; }   /* after Nov 2023 */

static void wall(char *b, size_t n, time_t t)
{
    if (!clock_set()) { b[0] = 0; return; }
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(b, n, "%Y-%m-%d %H:%M:%S", &tm);
}

static void tick(lv_timer_t *t)
{
    (void)t;
    if (plat_exclusive_on()) return;            /* a full-screen app has the Tab5: no rows until it's done */
    uint32_t now = plat_ms();
    char b[48];
    wall(b, sizeof b, R.t0 + (time_t)((now - R.st.started_ms) / 1000));   /* start + elapsed: rows stay in step */
    put(b);
    snprintf(b, sizeof b, ",%.3f", (now - R.st.started_ms) / 1000.0);
    put(b);
    for (int i = 0; i < R.n; i++) {
        float v;
        uint32_t ts;
        tsdb_info_t info;
        put(",");
        tsdb_touch(R.ch[i]);                         /* logging it: keep its sensor running */
        if (R.ch[i] < 0 || !tsdb_last(R.ch[i], &v, &ts) || now - ts > 2 * R.st.interval_ms) continue;
        int dec = tsdb_info(R.ch[i], &info) ? info.decimals + 1 : 3;   /* one digit more than shown */
        snprintf(b, sizeof b, "%.*f", dec > 6 ? 6 : dec, (double)v);
        put(b);
    }
    put("\n");
    R.st.rows++;
    if (R.len > FLUSH_AT || now - R.last_flush > FLUSH_MS) {
        if (!flush()) finish("The card is full or was removed.");
    }
}

bool rec_start(const rec_cfg_t *cfg)
{
    if (R.f) rec_stop();
    memset(&R.st, 0, sizeof R.st);
    R.n = 0;
    R.len = 0;
    if (!R.buf) R.buf = plat_realloc(NULL, BUF_N);
    if (!R.buf) { snprintf(R.st.error, sizeof R.st.error, "Not enough memory."); changed(); return false; }
    if (cfg->n > 0) {
        for (int i = 0; i < cfg->n && i < REC_MAX_CH; i++) {
            int c = tsdb_find(cfg->ch[i]);
            if (c >= 0) R.ch[R.n++] = c;
        }
    } else {
        for (int c = 0; c < tsdb_count() && R.n < REC_MAX_CH; c++) R.ch[R.n++] = c;
    }
    if (!R.n) { snprintf(R.st.error, sizeof R.st.error, "No sensor channels to record."); changed(); return false; }
    R.st.interval_ms = cfg->interval_ms ? cfg->interval_ms : 1000;
    if (R.st.interval_ms < 100) R.st.interval_ms = 100;
    if (R.st.interval_ms > 3600000) R.st.interval_ms = 3600000;

    char dir[64], real[200];
    snprintf(dir, sizeof dir, "%s", cfg->dir[0] ? cfg->dir : "/sd/logs");
    plat_path(dir, real, sizeof real);
    plat_mkdir(real);
    time_t now = time(NULL);
    char stamp[32];
    if (clock_set()) { struct tm tm; localtime_r(&now, &tm); strftime(stamp, sizeof stamp, "%Y-%m-%d-%H%M%S", &tm); }
    else snprintf(stamp, sizeof stamp, "boot-%lu", (unsigned long)(plat_ms() / 1000));
    snprintf(R.st.path, sizeof R.st.path, "%s/bench-%s.csv", dir, stamp);
    plat_path(R.st.path, real, sizeof real);
    R.f = fopen(real, "w");
    if (!R.f) {
        snprintf(R.st.error, sizeof R.st.error, "Couldn't create the log (%s).", strerror(errno));
        changed();
        return false;
    }
    char b[96];
    wall(b, sizeof b, now);
    R.t0 = now;
    /* UTF-8 byte-order mark first, so spreadsheets read the unit symbols (°C) correctly */
    snprintf(R.buf, BUF_N, "\xef\xbb\xbf# Bench OS data log, started %s, every %lu ms\ntime,elapsed_s", b[0] ? b : "(clock not set)", (unsigned long)R.st.interval_ms);
    R.len = strlen(R.buf);
    for (int i = 0; i < R.n; i++) {
        tsdb_info_t info;
        tsdb_info(R.ch[i], &info);
        char h[64];
        snprintf(h, sizeof h, "%s (%s)", info.name, info.unit);
        put(",");
        put_cell(h);
    }
    put("\n");
    R.st.active = true;
    R.st.channels = R.n;
    R.st.started_ms = plat_ms();
    R.last_flush = R.st.started_ms;
    if (!flush()) { finish("Couldn't write to the card."); return false; }
    R.timer = lv_timer_create(tick, R.st.interval_ms, NULL);
    plat_sound("record");
    changed();
    return true;
}

void rec_stop(void) { finish(NULL); }
