// Air Quality: the backpack's SCD30 (CO2, temperature, humidity) and ENS160/161 (TVOC, eCO2,
// AQI) in one window: a plain-words verdict at the top, CO2 over time (the measured CO2 and the
// gas sensor's estimate), and tiles for the rest. All of it is tsdb channels, so Dashboards and
// the Recorder see the same numbers.
#include <stdio.h>
#include <string.h>
#include "t5desk/app.h"
#include "t5desk/pchart.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/tsdb.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

static const uint32_t SPANS[] = { 600, 3600, 86400 };
static const char *const SPAN_NAMES[] = { "Last 10 minutes", "Last hour", "Last 24 hours" };
static const char *const AQI_WORDS[] = { "", "Excellent", "Good", "Moderate", "Poor", "Unhealthy" };

static struct {
    wm_win_t *w;
    lv_obj_t *disc, *word, *head, *detail, *chart, *tiles[4];
    lv_timer_t *tick;
    char ens[8];                       /* "ens161" or "ens160" */
    int span;
} AQ;

static bool latest(const char *id, float *v)
{
    int ch = tsdb_find(id);
    tsdb_info_t in;
    uint32_t t;
    if (ch < 0 || !tsdb_info(ch, &in) || !in.live || !tsdb_last(ch, v, &t)) return false;
    return (int32_t)(plat_ms() - t) < 30000;            /* a stale reading isn't a reading */
}
static void ens_id(char *out, size_t n, const char *what) { snprintf(out, n, "%s.%s", AQ.ens, what); }

static void verdict(void)
{
    float co2 = 0, tvoc = 0, aqi_f = 0;
    char id[32];
    bool have_co2 = latest("scd30.co2", &co2);
    ens_id(id, sizeof id, "tvoc");
    bool have_tvoc = latest(id, &tvoc);
    ens_id(id, sizeof id, "aqi");
    bool have_aqi = latest(id, &aqi_f);
    int aqi = have_aqi ? LV_CLAMP(1, (int)(aqi_f + 0.5f), 5) : 0;
    int valid = plat_air_validity();
    uint32_t col = C_OK;
    const char *word = "Good", *head;
    if (!have_co2 && !have_aqi) {
        col = C_DIM; word = "--";
        head = valid >= 1 ? "The gas sensor is warming up." : "No air sensors are answering.";
    } else if (have_co2) {
        if (co2 < 800) head = "The air is fresh.";
        else if (co2 < 1000) head = "The air is fine.";
        else if (co2 < 1400) { col = C_WARN; word = "Fair"; head = "It's getting stuffy. Open a window?"; }
        else if (co2 < 2000) { col = C_WARN; word = "Stale"; head = "The air is stale. Time to let some in."; }
        else { col = C_DOWN; word = "Poor"; head = "The air is poor. Ventilate now."; }
    } else head = aqi <= 2 ? "The air is clean." : "There's something in the air.";
    /* lots of VOCs trumps fresh CO2 */
    if (aqi == 5) { col = C_DOWN; word = "Poor"; head = "Lots of fumes in the air. Ventilate now."; }
    else if (aqi == 4 && col != C_DOWN) { col = C_WARN; word = "Fair"; head = "Some fumes in the air (paint, cleaning, cooking?)."; }
    lv_obj_set_style_bg_color(AQ.disc, lv_color_hex(col), 0);
    lv_label_set_text(AQ.word, word);
    lv_obj_set_style_text_color(AQ.word, lv_color_hex(col == C_DIM ? C_INK2 : col), 0);
    lv_label_set_text(AQ.head, head);
    char d[160] = "", part[64];
    if (have_co2) { snprintf(part, sizeof part, "CO2 %.0f ppm", co2); strcat(d, part); }
    if (have_tvoc) { snprintf(part, sizeof part, "%sTVOC %.0f ppb", d[0] ? " \xc2\xb7 " : "", tvoc); strcat(d, part); }
    if (aqi) { snprintf(part, sizeof part, "%sAQI %d, %s", d[0] ? " \xc2\xb7 " : "", aqi, AQI_WORDS[aqi]); strcat(d, part); }
    if (valid == 1) strcat(d, d[0] ? " \xc2\xb7 gas sensor warming up" : "Gas sensor warming up (about 3 minutes)");
    else if (valid == 2) strcat(d, d[0] ? " \xc2\xb7 gas sensor settling in" : "Gas sensor settling in (its first hour)");
    else if (valid < 0 && have_co2) strcat(d, " \xc2\xb7 no gas sensor");
    if (!d[0]) snprintf(d, sizeof d, "Plug an SCD30 or ENS160 into the backpack.");
    lv_label_set_text(AQ.detail, d);
}
static void on_tick(lv_timer_t *t) { (void)t; verdict(); }

static void apply_span(void)
{
    pc_cfg_t c = *pchart_cfg(AQ.chart);
    c.window_s = SPANS[AQ.span];
    pchart_set_cfg(AQ.chart, &c);
    for (int i = 0; i < 4; i++) { c = *pchart_cfg(AQ.tiles[i]); c.window_s = SPANS[AQ.span]; pchart_set_cfg(AQ.tiles[i], &c); }
}
static void on_span(lv_event_t *e) { AQ.span = ui_popup_get(lv_event_get_current_target_obj(e)); plat_setting_set("aq_span", AQ.span); apply_span(); }
static void on_dash(lv_event_t *e) { (void)e; app_open("dashboards", NULL); }

static void closed(wm_win_t *w)
{
    (void)w;
    if (AQ.tick) lv_timer_delete(AQ.tick);
    memset(&AQ, 0, sizeof AQ);
}

static lv_obj_t *pane(lv_obj_t *parent, const pc_cfg_t *c)
{
    lv_obj_t *h = lv_obj_create(parent);
    lv_obj_remove_style_all(h);
    lv_obj_set_height(h, PT(76));
    lv_obj_set_flex_grow(h, 1);
    lv_obj_t *p = pchart_create(h, c);
    lv_obj_set_size(p, LV_PCT(100), LV_PCT(100));
    return p;
}

static void air_open(const char *arg)
{
    (void)arg;
    if (AQ.w) { wm_focus(AQ.w); return; }
    snprintf(AQ.ens, sizeof AQ.ens, "%s", tsdb_find("ens160.tvoc") >= 0 && tsdb_find("ens161.tvoc") < 0 ? "ens160" : "ens161");
    AQ.span = LV_CLAMP(0, plat_setting_get("aq_span", 1), 2);
    wm_win_cfg_t c = { .title = "Air Quality", .x = -1, .w = 440, .h = 318, .resizable = true, .min_w = 360, .min_h = 260,
                       .app_name = "Air Quality", .on_close = closed };
    AQ.w = wm_window(&c);
    lv_obj_t *b = wm_content(AQ.w);
    ui_flex(b, LV_FLEX_FLOW_COLUMN, 6, 8);

    /* the verdict */
    lv_obj_t *top = lv_obj_create(b);
    lv_obj_remove_style_all(top);
    lv_obj_set_size(top, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(top, LV_FLEX_FLOW_ROW, 8, 0);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *badge = lv_obj_create(top);
    lv_obj_remove_style_all(badge);
    lv_obj_set_size(badge, PT(58), LV_SIZE_CONTENT);
    ui_flex(badge, LV_FLEX_FLOW_COLUMN, 2, 0);
    lv_obj_set_flex_align(badge, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    AQ.disc = lv_obj_create(badge);
    lv_obj_remove_style_all(AQ.disc);
    lv_obj_set_size(AQ.disc, PT(22), PT(22));
    lv_obj_set_style_radius(AQ.disc, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(AQ.disc, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(AQ.disc, ui_line(), 0);
    lv_obj_set_style_border_color(AQ.disc, lv_color_hex(C_INK), 0);
    AQ.word = ui_label(badge, "", T5F_LABEL, C_INK);
    lv_obj_t *txt = lv_obj_create(top);
    lv_obj_remove_style_all(txt);
    lv_obj_set_height(txt, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(txt, 1);
    ui_flex(txt, LV_FLEX_FLOW_COLUMN, 2, 0);
    AQ.head = ui_label(txt, "", T5F_TITLE, C_INK);
    lv_label_set_long_mode(AQ.head, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(AQ.head, LV_PCT(100));
    AQ.detail = ui_label(txt, "", T5F_BODY, C_INK2);
    lv_label_set_long_mode(AQ.detail, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(AQ.detail, LV_PCT(100));

    /* CO2 over time: measured (SCD30) and estimated (ENS16x, dashed gray) */
    pc_cfg_t lc = { .type = PC_LINE, .ns = 2, .window_s = SPANS[AQ.span] };
    snprintf(lc.ch[0], sizeof lc.ch[0], "scd30.co2");
    snprintf(lc.ch[1], sizeof lc.ch[1], "%s.eco2", AQ.ens);
    lv_obj_t *ch = lv_obj_create(b);
    lv_obj_remove_style_all(ch);
    lv_obj_set_width(ch, LV_PCT(100));
    lv_obj_set_flex_grow(ch, 1);
    AQ.chart = pchart_create(ch, &lc);
    lv_obj_set_size(AQ.chart, LV_PCT(100), LV_PCT(100));
    pchart_link(AQ.chart, 41);
    wm_help(AQ.chart, "CO2", "Blue is the CO2 the SCD30 measures; purple is the gas sensor's estimate from other gases.");

    /* the rest, as tiles */
    lv_obj_t *row = lv_obj_create(b);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(row, LV_FLEX_FLOW_ROW, 6, 0);
    static const char *const what[4] = { "scd30.temp", "scd30.rh", "tvoc", "aqi" };
    for (int i = 0; i < 4; i++) {
        pc_cfg_t sc = { .type = PC_STAT, .ns = 1, .window_s = SPANS[AQ.span] };
        if (i < 2) snprintf(sc.ch[0], sizeof sc.ch[0], "%s", what[i]);
        else ens_id(sc.ch[0], sizeof sc.ch[0], what[i]);
        if (i == 3) { sc.warn = 4; sc.down = 5; }
        AQ.tiles[i] = pane(row, &sc);
        pchart_link(AQ.tiles[i], 41);
    }

    lv_obj_t *bot = lv_obj_create(b);
    lv_obj_remove_style_all(bot);
    lv_obj_set_size(bot, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(bot, LV_FLEX_FLOW_ROW, 8, 0);
    lv_obj_set_flex_align(bot, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    wm_item_t si[3];
    for (int i = 0; i < 3; i++) si[i] = (wm_item_t){ .label = SPAN_NAMES[i] };
    lv_obj_t *slot = ui_labeled(bot, "Show:", 40);
    lv_obj_set_width(lv_obj_get_parent(slot), LV_SIZE_CONTENT);
    ui_popup(slot, si, 3, AQ.span, 130, on_span, NULL);
    lv_obj_t *sp = lv_obj_create(bot);
    lv_obj_remove_style_all(sp);
    lv_obj_set_size(sp, 1, 1);
    lv_obj_set_flex_grow(sp, 1);
    lv_obj_t *db = ui_button(bot, "Open Dashboards", false, on_dash, NULL);
    wm_help(db, "Dashboards", "Every air reading is a channel there too, and the Recorder can log them.");
    AQ.tick = lv_timer_create(on_tick, 1000, NULL);
    verdict();
}

static const app_t AIR = { "air", "Air Quality", "air", air_open, APP_APPLICATION };
void app_air_register(void) { app_register(&AIR); }
