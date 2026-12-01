// Time-series store. Portable C; buffers come from malloc (PSRAM on the device for blocks
// over 4 KB). Each channel: 4096 raw samples, 2880 x 10 s buckets (8 h), 1440 x 60 s (24 h).
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "t5desk/plat.h"
#include "t5desk/tsdb.h"

#define RAW_N  4096
#define B10_N  2880
#define B60_N  1440

typedef struct { uint32_t t; float v; } raw_t;
typedef struct { uint32_t t; float min, max, sum; uint32_t n; } bucket_t;
typedef struct { bucket_t *b; int n, head, count; uint32_t span; } ring_t;

typedef struct {
    tsdb_info_t info;
    raw_t *raw;
    int raw_head, raw_count;
    ring_t r10, r60;
    volatile uint32_t seen_ms;   /* last time a chart on screen or the recorder used it */
} chan_t;

static PSRAM_BSS chan_t s_ch[TSDB_MAX_CH];
static int s_n;

/* Temperatures are kept in Celsius and shown in the unit chosen in Control Panels: readers get
 * values and the unit converted, writers always push Celsius. */
static volatile bool s_f;
#define DEG_C "\xc2\xb0""C"
static bool is_c(const chan_t *c) { return !strcmp(c->info.unit, DEG_C); }
static float show(const chan_t *c, float v) { return s_f && is_c(c) ? v * 9.f / 5.f + 32.f : v; }
void tsdb_set_fahrenheit(bool on) { s_f = on; }
bool tsdb_fahrenheit(void) { return s_f; }
bool tsdb_is_temp(int ch) { return ch >= 0 && ch < s_n && is_c(&s_ch[ch]); }
float tsdb_temp(float c) { return s_f ? c * 9.f / 5.f + 32.f : c; }
const char *tsdb_temp_unit(void) { return s_f ? "\xc2\xb0""F" : DEG_C; }

static bool ring_init(ring_t *r, int n, uint32_t span)
{
    r->b = calloc(n, sizeof *r->b);
    r->n = n; r->span = span; r->head = r->count = 0;
    return r->b != NULL;
}

static void ring_add(ring_t *r, uint32_t t, float v)
{
    uint32_t start = t - t % r->span;
    bucket_t *cur = r->count ? &r->b[(r->head + r->n - 1) % r->n] : NULL;
    if (!cur || cur->t != start) {
        cur = &r->b[r->head];
        r->head = (r->head + 1) % r->n;
        if (r->count < r->n) r->count++;
        *cur = (bucket_t){ start, v, v, 0, 0 };
    }
    if (v < cur->min) cur->min = v;
    if (v > cur->max) cur->max = v;
    cur->sum += v;
    cur->n++;
}

int tsdb_find(const char *id)
{
    for (int i = 0; i < s_n; i++) if (!strcmp(s_ch[i].info.id, id)) return i;
    return -1;
}

int tsdb_channel(const char *id, const char *name, const char *unit, const char *source, int decimals)
{
    plat_lock();
    int i = tsdb_find(id);
    if (i < 0 && s_n < TSDB_MAX_CH) {
        chan_t *c = &s_ch[s_n];
        memset(c, 0, sizeof *c);
        c->raw = calloc(RAW_N, sizeof *c->raw);
        if (c->raw && ring_init(&c->r10, B10_N, 10000) && ring_init(&c->r60, B60_N, 60000)) i = s_n++;
    }
    if (i >= 0) {
        tsdb_info_t *in = &s_ch[i].info;
        strncpy(in->id, id, sizeof in->id - 1);
        strncpy(in->name, name ? name : id, sizeof in->name - 1);
        strncpy(in->unit, unit ? unit : "", sizeof in->unit - 1);
        strncpy(in->source, source ? source : "", sizeof in->source - 1);
        in->decimals = decimals;
        in->live = true;
    }
    plat_unlock();
    return i;
}

void tsdb_set_live(int ch, bool live) { if (ch >= 0 && ch < s_n) s_ch[ch].info.live = live; }
void tsdb_touch(int ch) { if (ch >= 0 && ch < s_n) s_ch[ch].seen_ms = plat_ms() | 1; }
uint32_t tsdb_seen(int ch) { return ch >= 0 && ch < s_n ? s_ch[ch].seen_ms : 0; }
int tsdb_count(void) { return s_n; }

bool tsdb_info(int ch, tsdb_info_t *out)
{
    if (ch < 0 || ch >= s_n) return false;
    plat_lock();
    *out = s_ch[ch].info;
    plat_unlock();
    if (s_f && !strcmp(out->unit, DEG_C)) strcpy(out->unit, "\xc2\xb0""F");
    return true;
}

void tsdb_push(int ch, uint32_t t, float v)
{
    if (ch < 0 || ch >= s_n || isnan(v)) return;
    chan_t *c = &s_ch[ch];
    plat_lock();
    c->raw[c->raw_head] = (raw_t){ t, v };
    c->raw_head = (c->raw_head + 1) % RAW_N;
    if (c->raw_count < RAW_N) c->raw_count++;
    ring_add(&c->r10, t, v);
    ring_add(&c->r60, t, v);
    plat_unlock();
}

bool tsdb_last(int ch, float *v, uint32_t *t)
{
    if (ch < 0 || ch >= s_n || !s_ch[ch].raw_count) return false;
    plat_lock();
    raw_t r = s_ch[ch].raw[(s_ch[ch].raw_head + RAW_N - 1) % RAW_N];
    plat_unlock();
    if (v) *v = show(&s_ch[ch], r.v);
    if (t) *t = r.t;
    return true;
}

/* Oldest raw sample time held. */
static uint32_t raw_oldest(chan_t *c) { return c->raw[(c->raw_head + RAW_N - c->raw_count) % RAW_N].t; }

static int query_raw(chan_t *c, uint32_t from, uint32_t to, int max, tsdb_pt_t *out)
{
    /* count samples in range first, then decimate evenly into max min/max buckets */
    int n = 0, first = -1;
    for (int k = 0; k < c->raw_count; k++) {
        raw_t *r = &c->raw[(c->raw_head + RAW_N - c->raw_count + k) % RAW_N];
        if (r->t < from) continue;
        if (r->t > to) break;
        if (first < 0) first = k;
        n++;
    }
    if (!n) return 0;
    int per = (n + max - 1) / max, o = 0;
    for (int k = first, left = n; left > 0; ) {
        int take = left < per ? left : per;
        tsdb_pt_t p = { 0, INFINITY, -INFINITY, 0 };
        float sum = 0;
        for (int j = 0; j < take; j++, k++) {
            raw_t *r = &c->raw[(c->raw_head + RAW_N - c->raw_count + k) % RAW_N];
            if (!j) p.t = r->t;
            if (r->v < p.min) p.min = r->v;
            if (r->v > p.max) p.max = r->v;
            sum += r->v;
        }
        p.avg = sum / take;
        out[o++] = p;
        left -= take;
    }
    return o;
}

static int query_ring(ring_t *r, uint32_t from, uint32_t to, int max, tsdb_pt_t *out)
{
    int n = 0, first = -1;
    for (int k = 0; k < r->count; k++) {
        bucket_t *b = &r->b[(r->head + r->n - r->count + k) % r->n];
        if (b->t + r->span <= from) continue;
        if (b->t > to) break;
        if (first < 0) first = k;
        n++;
    }
    if (!n) return 0;
    int per = (n + max - 1) / max, o = 0;
    for (int k = first, left = n; left > 0; ) {
        int take = left < per ? left : per;
        tsdb_pt_t p = { 0, INFINITY, -INFINITY, 0 };
        float sum = 0;
        uint32_t cnt = 0;
        for (int j = 0; j < take; j++, k++) {
            bucket_t *b = &r->b[(r->head + r->n - r->count + k) % r->n];
            if (!j) p.t = b->t;
            if (b->min < p.min) p.min = b->min;
            if (b->max > p.max) p.max = b->max;
            sum += b->sum;
            cnt += b->n;
        }
        p.avg = cnt ? sum / cnt : 0;
        out[o++] = p;
        left -= take;
    }
    return o;
}

int tsdb_query(int ch, uint32_t from, uint32_t to, int max, tsdb_pt_t *out)
{
    if (ch < 0 || ch >= s_n || max <= 0) return 0;
    chan_t *c = &s_ch[ch];
    plat_lock();
    int o = 0;
    /* raw samples when they reach back to the window's start, or back to the oldest data there is
     * (after a restart, before the raw ring has wrapped): finer than the buckets */
    bool raw_all = c->raw_count && c->r10.count &&
                   c->r10.b[(c->r10.head + c->r10.n - c->r10.count) % c->r10.n].t + c->r10.span > raw_oldest(c);
    if (c->raw_count && (raw_oldest(c) <= from || raw_all)) o = query_raw(c, from, to, max, out);
    else if (to - from <= 8u * 3600 * 1000 && c->r10.count) o = query_ring(&c->r10, from, to, max, out);
    else o = query_ring(&c->r60, from, to, max, out);
    if (!o && c->raw_count) o = query_raw(c, from, to, max, out);   /* window newer than buckets */
    plat_unlock();
    if (s_f && is_c(c))
        for (int i = 0; i < o; i++) { out[i].min = show(c, out[i].min); out[i].max = show(c, out[i].max); out[i].avg = show(c, out[i].avg); }
    return o;
}

bool tsdb_stats(int ch, uint32_t from, uint32_t to, float *mn, float *mx, float *avg)
{
    tsdb_pt_t p[64];
    int n = tsdb_query(ch, from, to, 64, p);
    if (!n) return false;
    float a = INFINITY, b = -INFINITY, s = 0;
    for (int i = 0; i < n; i++) { if (p[i].min < a) a = p[i].min; if (p[i].max > b) b = p[i].max; s += p[i].avg; }
    if (mn) *mn = a;
    if (mx) *mx = b;
    if (avg) *avg = s / n;
    return true;
}
