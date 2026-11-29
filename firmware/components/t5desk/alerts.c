// Alerts: thresholds on any channel, checked once a second on the UI task. A reading that
// crosses a threshold (and stays past it for two checks, so one noisy sample doesn't) trips the
// alert: the alert sound if asked, and a note saying what and how much. It re-arms once the
// reading is back inside by 2% of the threshold, so a value hovering on the line doesn't nag.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "t5desk/alerts.h"
#include "t5desk/plat.h"
#include "t5desk/tsdb.h"
#include "t5desk/wm.h"

#define MAXA 16
#define FILE_V "/data/alerts.txt"
typedef struct {
    char id[32];
    alert_t a;
    int state, pending;           /* state: -1 below, 0 inside, 1 above (tripped) */
} entry_t;
static entry_t A[MAXA];
static int s_n;

static entry_t *find(const char *id) { for (int i = 0; i < s_n; i++) if (!strcmp(A[i].id, id)) return &A[i]; return NULL; }
static void save(void)
{
    char real[200];
    plat_path(FILE_V, real, sizeof real);
    FILE *f = fopen(real, "w");
    if (!f) return;
    for (int i = 0; i < s_n; i++)
        fprintf(f, "%s %d %g %d %g %d\n", A[i].id, A[i].a.has_above, A[i].a.above, A[i].a.has_below, A[i].a.below, A[i].a.sound);
    fclose(f);
}
static void load(void)
{
    char real[200], line[160];
    plat_path(FILE_V, real, sizeof real);
    FILE *f = fopen(real, "r");
    if (!f) return;
    while (s_n < MAXA && fgets(line, sizeof line, f)) {
        entry_t e = { 0 };
        int ha, hb, so;
        if (sscanf(line, "%31s %d %f %d %f %d", e.id, &ha, &e.a.above, &hb, &e.a.below, &so) == 6) {
            e.a.has_above = ha; e.a.has_below = hb; e.a.sound = so;
            A[s_n++] = e;
        }
    }
    fclose(f);
}

bool alert_get(const char *id, alert_t *out)
{
    entry_t *e = find(id);
    if (!e) return false;
    if (out) *out = e->a;
    return true;
}
void alert_set(const char *id, const alert_t *a)
{
    entry_t *e = find(id);
    if (!a || (!a->has_above && !a->has_below)) {             /* clear */
        if (e) { *e = A[--s_n]; save(); }
        return;
    }
    if (!e) {
        if (s_n >= MAXA) return;
        e = &A[s_n++];
        memset(e, 0, sizeof *e);
        snprintf(e->id, sizeof e->id, "%s", id);
    }
    e->a = *a;
    e->state = e->pending = 0;
    save();
}
int alert_state(const char *id) { entry_t *e = find(id); return e ? e->state : 0; }

static void say(entry_t *e, float v, int dir)
{
    int ch = tsdb_find(e->id);
    tsdb_info_t in;
    if (!tsdb_info(ch, &in)) return;
    char title[96], msg[160];
    snprintf(title, sizeof title, "%s is %s %.*f %s.", in.name, dir > 0 ? "above" : "below", in.decimals, dir > 0 ? e->a.above : e->a.below, in.unit);
    snprintf(msg, sizeof msg, "It reads %.*f %s (%s). Change or remove the alert in Data Logger.", in.decimals, v, in.unit, in.source);
    if (e->a.sound) plat_sound("alert");
    static const char *const ok[] = { "OK" };
    if (!wm_modal()) wm_alert_kind(WM_CAUTION, title, msg, ok, 1, 0, NULL, NULL);
}
static void check(lv_timer_t *t)
{
    (void)t;
    if (plat_exclusive_on()) return;                          /* a full-screen app has the Tab5 */
    uint32_t now = plat_ms();
    for (int i = 0; i < s_n; i++) {
        entry_t *e = &A[i];
        int ch = tsdb_find(e->id);
        tsdb_touch(ch);                                       /* an alert keeps its sensor running */
        float v;
        uint32_t ts;
        if (!tsdb_last(ch, &v, &ts) || (int32_t)(now - ts) > 10000 || isnan(v)) continue;
        int dir = e->a.has_above && v > e->a.above ? 1 : e->a.has_below && v < e->a.below ? -1 : 0;
        if (dir && dir != e->state) {
            if (++e->pending >= 2) { e->state = dir; e->pending = 0; say(e, v, dir); }
        } else if (!dir && e->state) {
            float th = e->state > 0 ? e->a.above : e->a.below, margin = fabsf(th) * 0.02f;
            if ((e->state > 0 && v < th - margin) || (e->state < 0 && v > th + margin)) e->state = 0;
            e->pending = 0;
        } else e->pending = 0;
    }
}
void alerts_init(void)
{
    static bool done;
    if (done) return;
    done = true;
    load();
    lv_timer_create(check, 1000, NULL);
}
