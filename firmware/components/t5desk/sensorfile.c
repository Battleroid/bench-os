// Sensor files: an I2C sensor described in a file, no code. Each /data/sensors/*.toml (and
// /sd/sensors/*.toml) is one chip on the backpack's I2C bus; Bench OS polls it on a thread of its
// own and pushes each reading to a tsdb channel, so it shows in Dashboards, the Data Logger, alerts
// and Web Sharing like the built-in sensors. For a chip with simple registers; one that needs
// commands with timing or arithmetic is a Lua sensor app (see the Temp & Humidity sample).
//
//   name = "TMP117"              # shown as the channel's source
//   address = 0x48
//   interval_ms = 1000           # how often (default 1000)
//   init = [0x01, 0x02, 0x20]    # optional: bytes written once, before the first reading
//
//   [[reading]]                  # one per value (up to 4)
//   id = "tmp117.temp"           # a channel id of its own
//   name = "Temperature"
//   unit = "°C"
//   register = 0x00              # read from this register...
//   command = [0xFD]             # ...or write these bytes, wait delay_ms, then read
//   delay_ms = 10
//   bytes = 2                    # how many to read (1 to 8)
//   at = 0                       # where the value starts in what's read (default 0)
//   format = "s16be"             # u8 s8 u16be s16be u16le s16le u24be u32be s32be
//   scale = 0.0078125            # value = raw * scale + offset
//   offset = 0
//   decimals = 2
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "t5desk/plat.h"
#include "t5desk/sensorfile.h"
#include "t5desk/tsdb.h"

#define MAX_FILES 8
#define MAX_READ 4
typedef struct {
    char id[32], name[32], unit[12], fmt[8];
    int reg, nbytes, at, delay_ms, decimals, ncmd, ch;
    uint8_t cmd[8];
    float scale, offset;
} rd_t;
typedef struct {
    char name[24], file[64];
    int addr, interval_ms, ninit, nread, fails;
    uint8_t init[16];
    bool inited;
    uint32_t next;
    rd_t r[MAX_READ];
} sf_t;
static sf_t *s_sf;              /* MAX_FILES of them */
static int s_n;
static bool s_started;

/* ---- a small TOML reader: key = value, "strings", numbers (0x hex too), [lists], [[reading]] ---- */
static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t') s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) *--e = 0;
    return s;
}
static int list(const char *v, uint8_t *out, int max)
{
    int n = 0;
    for (const char *p = strchr(v, '['); p && *p && n < max; ) {
        p++;
        while (*p == ' ') p++;
        if (*p == ']' || !*p) break;
        out[n++] = (uint8_t)strtol(p, NULL, 0);
        p = strchr(p, ',');
    }
    return n;
}
static void str(char *dst, size_t n, const char *v)
{
    const char *a = strchr(v, '"'), *b = a ? strchr(a + 1, '"') : NULL;
    if (a && b) snprintf(dst, n, "%.*s", (int)(b - a - 1), a + 1);
    else snprintf(dst, n, "%s", v);
}
static bool load(const char *path, const char *fname, sf_t *s)
{
    char real[200];
    plat_path(path, real, sizeof real);
    FILE *f = fopen(real, "r");
    if (!f) return false;
    memset(s, 0, sizeof *s);
    snprintf(s->file, sizeof s->file, "%s", fname);
    snprintf(s->name, sizeof s->name, "%.*s", (int)(strcspn(fname, ".")), fname);
    s->addr = -1;
    s->interval_ms = 1000;
    rd_t *r = NULL;
    char line[200];
    while (fgets(line, sizeof line, f)) {
        char *hash = strchr(line, '#');
        if (hash) *hash = 0;
        line[strcspn(line, "\n")] = 0;
        char *t = trim(line);
        if (!strcmp(t, "[[reading]]")) {
            r = s->nread < MAX_READ ? &s->r[s->nread++] : NULL;
            if (r) { memset(r, 0, sizeof *r); r->reg = -1; r->nbytes = 2; r->scale = 1; r->decimals = 2; r->ch = -1; snprintf(r->fmt, sizeof r->fmt, "u16be"); }
            continue;
        }
        char *eq = strchr(t, '=');
        if (!eq) continue;
        *eq = 0;
        char *k = trim(t), *v = trim(eq + 1);
        if (!r) {
            if (!strcmp(k, "name")) str(s->name, sizeof s->name, v);
            else if (!strcmp(k, "address")) s->addr = (int)strtol(v, NULL, 0);
            else if (!strcmp(k, "interval_ms")) s->interval_ms = atoi(v);
            else if (!strcmp(k, "init")) s->ninit = list(v, s->init, sizeof s->init);
        } else {
            if (!strcmp(k, "id")) str(r->id, sizeof r->id, v);
            else if (!strcmp(k, "name")) str(r->name, sizeof r->name, v);
            else if (!strcmp(k, "unit")) str(r->unit, sizeof r->unit, v);
            else if (!strcmp(k, "format")) str(r->fmt, sizeof r->fmt, v);
            else if (!strcmp(k, "register")) r->reg = (int)strtol(v, NULL, 0);
            else if (!strcmp(k, "command")) r->ncmd = list(v, r->cmd, sizeof r->cmd);
            else if (!strcmp(k, "delay_ms")) r->delay_ms = atoi(v);
            else if (!strcmp(k, "bytes")) r->nbytes = atoi(v);
            else if (!strcmp(k, "at")) r->at = atoi(v);
            else if (!strcmp(k, "scale")) r->scale = strtof(v, NULL);
            else if (!strcmp(k, "offset")) r->offset = strtof(v, NULL);
            else if (!strcmp(k, "decimals")) r->decimals = atoi(v);
        }
    }
    fclose(f);
    if (s->addr < 0x08 || s->addr > 0x77 || !s->nread) return false;
    if (s->interval_ms < 50) s->interval_ms = 50;
    for (int i = 0; i < s->nread; i++) {
        rd_t *q = &s->r[i];
        if (q->nbytes < 1) q->nbytes = 1;
        if (q->nbytes > 8) q->nbytes = 8;
        if (!q->id[0]) snprintf(q->id, sizeof q->id, "%s.%d", s->name, i);
        if (!q->name[0]) snprintf(q->name, sizeof q->name, "%s", q->id);
    }
    return true;
}

/* ---- reading ------------------------------------------------------------------------------- */
static bool decode(const rd_t *r, const uint8_t *b, int n, float *out)
{
    const char *f = r->fmt;
    const uint8_t *p = b + r->at;
    int need = !strcmp(f, "u8") || !strcmp(f, "s8") ? 1 : !strncmp(f, "u24", 3) ? 3 : !strncmp(f, "u32", 3) || !strncmp(f, "s32", 3) ? 4 : 2;
    if (r->at < 0 || r->at + need > n) return false;
    double raw;
    if (!strcmp(f, "u8")) raw = p[0];
    else if (!strcmp(f, "s8")) raw = (int8_t)p[0];
    else if (!strcmp(f, "u16be")) raw = (uint16_t)(p[0] << 8 | p[1]);
    else if (!strcmp(f, "s16be")) raw = (int16_t)(p[0] << 8 | p[1]);
    else if (!strcmp(f, "u16le")) raw = (uint16_t)(p[1] << 8 | p[0]);
    else if (!strcmp(f, "s16le")) raw = (int16_t)(p[1] << 8 | p[0]);
    else if (!strcmp(f, "u24be")) raw = (uint32_t)(p[0] << 16 | p[1] << 8 | p[2]);
    else if (!strcmp(f, "u32be")) raw = (uint32_t)((uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]);
    else if (!strcmp(f, "s32be")) raw = (int32_t)((uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]);
    else return false;
    *out = (float)(raw * r->scale + r->offset);
    return true;
}
static bool poll(sf_t *s)
{
    if (!s->inited && s->ninit) {
        if (!plat_i2c_write((uint8_t)s->addr, s->init, (size_t)s->ninit)) return false;
        plat_sleep_ms(10);
    }
    s->inited = true;
    bool any = false;
    uint32_t now = plat_ms();
    for (int i = 0; i < s->nread; i++) {
        rd_t *r = &s->r[i];
        uint8_t b[8];
        bool ok;
        if (r->ncmd) {
            ok = plat_i2c_write((uint8_t)s->addr, r->cmd, (size_t)r->ncmd);
            if (ok && r->delay_ms) plat_sleep_ms(r->delay_ms);
            ok = ok && plat_i2c_read((uint8_t)s->addr, NULL, 0, b, (size_t)r->nbytes);
        } else if (r->reg >= 0) {
            uint8_t reg = (uint8_t)r->reg;
            ok = plat_i2c_read((uint8_t)s->addr, &reg, 1, b, (size_t)r->nbytes);
        } else ok = plat_i2c_read((uint8_t)s->addr, NULL, 0, b, (size_t)r->nbytes);
        float v;
        if (ok && decode(r, b, r->nbytes, &v) && r->ch >= 0) { tsdb_push(r->ch, now, v); tsdb_set_live(r->ch, true); any = true; }
    }
    return any;
}
static void task(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t now = plat_ms(), soonest = now + 1000;
        for (int i = 0; i < s_n; i++) {
            sf_t *s = &s_sf[i];
            if ((int32_t)(now - s->next) >= 0) {
                if (plat_exclusive_on()) { s->next = now + 500; continue; }   /* a full-screen game has the device */
                if (poll(s)) s->fails = 0;
                else if (++s->fails == 3) {
                    s->inited = false;                                  /* unplugged? set it up again when it's back */
                    for (int k = 0; k < s->nread; k++) if (s->r[k].ch >= 0) tsdb_set_live(s->r[k].ch, false);
                }
                s->next = now + (uint32_t)(s->fails >= 3 ? 2000 : s->interval_ms);
            }
            if ((int32_t)(s->next - soonest) < 0) soonest = s->next;
        }
        int wait = (int)(soonest - plat_ms());
        plat_sleep_ms(wait < 10 ? 10 : wait > 1000 ? 1000 : wait);
    }
}

static void scan(const char *dir)
{
    char real[200];
    plat_path(dir, real, sizeof real);
    DIR *d = opendir(real);
    struct dirent *de;
    while (d && (de = readdir(d)) && s_n < MAX_FILES) {
        size_t l = strlen(de->d_name);
        if (l < 6 || strcmp(de->d_name + l - 5, ".toml")) continue;
        char path[200];
        snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
        sf_t *s = &s_sf[s_n];
        if (!load(path, de->d_name, s)) continue;
        char src[24];
        snprintf(src, sizeof src, "%.14s @ 0x%02X", s->name, s->addr);
        for (int k = 0; k < s->nread; k++) s->r[k].ch = tsdb_channel(s->r[k].id, s->r[k].name, s->r[k].unit, src, s->r[k].decimals);
        s_n++;
    }
    if (d) closedir(d);
}
void sensorfile_start(void)
{
    if (s_started) return;
    s_started = true;
    s_sf = plat_realloc(NULL, sizeof *s_sf * MAX_FILES);
    if (!s_sf) return;
    memset(s_sf, 0, sizeof *s_sf * MAX_FILES);
    scan("/data/sensors");
    scan("/sd/sensors");
    if (s_n) plat_thread(task, NULL, 4, "sensorfile");
}
int sensorfile_count(void) { return s_n; }
