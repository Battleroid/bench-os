// Mesh: messages, the node list and a map of a Meshtastic mesh, through a node on the USB-A
// port (the service is mesh.c). Portable.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include "t5desk/app.h"
#include "t5desk/mesh.h"
#include "t5desk/picio.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"
#include "src/misc/lv_text_private.h"
#if LV_USE_LODEPNG
#include "src/libs/lodepng/lodepng.h"
#endif

static PSRAM_BSS struct {
    wm_win_t *w;
    lv_obj_t *status, *count, *gps, *chan, *msgs, *field, *send, *nodes, *map;
    lv_timer_t *tick;
    wm_item_t items[2], phone_items[1];
    wm_menu_t menus[2];
    bool phone_was;
    bool dl_running;
    uint32_t ver;
    int channel, nmsgs_shown, nnodes_shown;
    int chan_idx[MESH_MAX_CHANNELS], nchan;
    char chan_sig[160];
} G;

static lv_obj_t *box(lv_obj_t *parent, lv_flex_flow_t flow, int gap)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(o, flow, gap, 0);
    return o;
}
static void time_text(uint32_t t, char *b, size_t n)
{
    if (!t) { snprintf(b, n, "--"); return; }
    time_t tt = (time_t)t;
    struct tm tm;
    localtime_r(&tt, &tm);
    bool h24 = plat_setting_get("h24", 0);
    if (h24) snprintf(b, n, "%d:%02d", tm.tm_hour, tm.tm_min);
    else snprintf(b, n, "%d:%02d %s", tm.tm_hour % 12 ? tm.tm_hour % 12 : 12, tm.tm_min, tm.tm_hour < 12 ? "AM" : "PM");
}
static void ago_text(uint32_t t, char *b, size_t n)
{
    uint32_t now = plat_unix_time();
    if (!t || !now) { snprintf(b, n, "never"); return; }
    uint32_t d = now > t ? now - t : 0;
    if (d < 90) snprintf(b, n, "just now");
    else if (d < 3600) snprintf(b, n, "%u min ago", (unsigned)(d / 60));
    else if (d < 86400) snprintf(b, n, "%u h ago", (unsigned)(d / 3600));
    else snprintf(b, n, "%u days ago", (unsigned)(d / 86400));
}
static double dist_km(int32_t la1, int32_t lo1, int32_t la2, int32_t lo2)
{
    double p1 = la1 * 1e-7 * M_PI / 180, p2 = la2 * 1e-7 * M_PI / 180, dl = (lo2 - lo1) * 1e-7 * M_PI / 180;
    double a = sin((p2 - p1) / 2) * sin((p2 - p1) / 2) + cos(p1) * cos(p2) * sin(dl / 2) * sin(dl / 2);
    return 6371.0 * 2 * atan2(sqrt(a), sqrt(1 - a));
}

/* ---- Messages ----------------------------------------------------------------------------------- */
static void paint_msgs(const mesh_t *m)
{
    lv_obj_clean(G.msgs);
    int shown = 0;
    for (int i = 0; i < m->nmsgs; i++) {
        const mesh_msg_t *g = &m->msgs[i];
        if (g->channel != G.channel || g->to != MESH_BROADCAST) continue;      /* direct messages: later */
        const mesh_node_t *n = mesh_node(m, g->from);
        lv_obj_t *row = box(G.msgs, LV_FLEX_FLOW_ROW, 0);
        lv_obj_set_flex_align(row, g->mine ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        lv_obj_t *b = box(row, LV_FLEX_FLOW_COLUMN, 2);
        lv_obj_set_width(b, LV_SIZE_CONTENT);
        lv_obj_set_style_max_width(b, LV_PCT(78), 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(g->mine ? 0xccccff : C_HI), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(b, lv_color_hex(C_INK2), 0);
        lv_obj_set_style_border_width(b, ui_hair(), 0);
        lv_obj_set_style_radius(b, PT(6), 0);
        lv_obj_set_style_pad_all(b, PT(5), 0);
        char head[64], t[24];
        time_text(g->time, t, sizeof t);
        if (g->mine) snprintf(head, sizeof head, "%s \xc2\xb7 %s", t, g->ack > 0 ? "delivered" : g->ack < 0 ? "not delivered" : "sent");
        else snprintf(head, sizeof head, "%s \xc2\xb7 %s", n && n->long_name[0] ? n->long_name : n ? n->short_name : "?", t);
        ui_label(b, head, T5F_META, g->ack < 0 ? 0xc42d16 : C_INK2);
        lv_obj_t *tx = ui_label(b, g->text, T5F_BODY, C_INK);
        lv_label_set_long_mode(tx, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_max_width(tx, PT(330), 0);
        lv_obj_set_width(tx, LV_SIZE_CONTENT);
        shown++;
    }
    if (!shown) ui_label(G.msgs, m->state == MESH_READY ? "No messages on this channel yet." : "", T5F_BODY, C_INK2);
    lv_obj_update_layout(G.msgs);
    lv_obj_scroll_to_y(G.msgs, LV_COORD_MAX, LV_ANIM_OFF);
}
static void on_chan(lv_event_t *e)
{
    int i = ui_popup_get(lv_event_get_current_target_obj(e));
    if (i >= 0 && i < G.nchan) G.channel = G.chan_idx[i];
    G.ver = 0;                                     /* repaint */
}
static void rebuild_channels(const mesh_t *m)
{
    char sig[sizeof G.chan_sig] = "";
    size_t o = 0;
    for (int i = 0; i < m->nchannels; i++)
        if (m->channels[i].role) o += snprintf(sig + o, sizeof sig - o, "%d%s;", m->channels[i].index, mesh_channel_name(m, m->channels[i].index));
    if (!strcmp(sig, G.chan_sig) && G.chan) return;
    snprintf(G.chan_sig, sizeof G.chan_sig, "%s", sig);
    lv_obj_t *slot = lv_obj_get_parent(G.chan);
    lv_obj_delete(G.chan);
    wm_item_t it[MESH_MAX_CHANNELS];
    char names[MESH_MAX_CHANNELS][20];
    memset(it, 0, sizeof it);
    G.nchan = 0;
    int sel = 0;
    for (int i = 0; i < m->nchannels && G.nchan < MESH_MAX_CHANNELS; i++) {
        if (!m->channels[i].role) continue;
        snprintf(names[G.nchan], sizeof names[0], "%s", mesh_channel_name(m, m->channels[i].index));
        it[G.nchan].label = names[G.nchan];
        if (m->channels[i].index == G.channel) sel = G.nchan;
        G.chan_idx[G.nchan++] = m->channels[i].index;
    }
    if (!G.nchan) { names[0][0] = 0; snprintf(names[0], sizeof names[0], "Primary"); it[0].label = names[0]; G.chan_idx[0] = 0; G.nchan = 1; }
    G.chan = ui_popup(slot, it, G.nchan, sel, 150, on_chan, NULL);
}
static void do_send(void)
{
    const char *t = lv_textarea_get_text(G.field);
    if (!t[0]) return;
    if (strlen(t) > MESH_TEXT_MAX) {
        static const char *const ok[] = { "OK" };
        wm_alert_kind(WM_CAUTION, "That message is too long.", "Meshtastic messages are up to 228 bytes.", ok, 1, 0, NULL, NULL);
        return;
    }
    if (mesh_send_text(G.channel, MESH_BROADCAST, t)) { lv_textarea_set_text(G.field, ""); plat_sound("click"); }
    else plat_sound("alert");
}
static void on_send(lv_event_t *e) { (void)e; do_send(); }

/* ---- Nodes ----------------------------------------------------------------------------------------- */
static void paint_nodes(const mesh_t *m)
{
    lv_obj_clean(G.nodes);
    const mesh_node_t *me = mesh_node(m, m->my_num);
    static const char *const H[] = { "Node", "Heard", "Signal or hops", "Battery", "Distance" };
    static const int W[] = { 190, 90, 90, 70, 80 };
    lv_obj_t *hr = box(G.nodes, LV_FLEX_FLOW_ROW, 6);
    for (int k = 0; k < 5; k++) { lv_obj_t *l = ui_label(hr, H[k], T5F_LABEL, C_INK2); lv_obj_set_width(l, PT(W[k])); }
    /* this node first, then by when they were last heard */
    int order[MESH_MAX_NODES], n = 0;
    for (int i = 0; i < m->nnodes; i++) order[n++] = i;
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0; j--) {
            const mesh_node_t *a = &m->nodes[order[j - 1]], *b = &m->nodes[order[j]];
            bool swap = b->num == m->my_num || (a->num != m->my_num && b->last_heard > a->last_heard);
            if (!swap) break;
            int t = order[j]; order[j] = order[j - 1]; order[j - 1] = t;
        }
    for (int i = 0; i < n; i++) {
        const mesh_node_t *x = &m->nodes[order[i]];
        lv_obj_t *r = box(G.nodes, LV_FLEX_FLOW_ROW, 6);
        lv_obj_set_style_pad_ver(r, PT(3), 0);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        char c[5][48];
        snprintf(c[0], sizeof c[0], "%s%s", x->long_name[0] ? x->long_name : x->id, x->num == m->my_num ? " (this one)" : "");
        if (x->num == m->my_num) snprintf(c[1], sizeof c[1], "-"); else ago_text(x->last_heard, c[1], sizeof c[1]);
        if (x->num == m->my_num) snprintf(c[2], sizeof c[2], "-");
        else if (x->hops > 0) snprintf(c[2], sizeof c[2], "%d hop%s away", x->hops, x->hops == 1 ? "" : "s");
        else snprintf(c[2], sizeof c[2], "%.1f dB", (double)x->snr);
        if (x->battery > 100) snprintf(c[3], sizeof c[3], "plugged in");
        else if (x->battery >= 0) snprintf(c[3], sizeof c[3], "%d%%", x->battery);
        else snprintf(c[3], sizeof c[3], "-");
        if (me && me->has_pos && x->has_pos && x != me) {
            double d = dist_km(me->lat_i, me->lon_i, x->lat_i, x->lon_i);
            if (d < 1) snprintf(c[4], sizeof c[4], "%d m", (int)(d * 1000)); else snprintf(c[4], sizeof c[4], "%.1f km", d);
        } else snprintf(c[4], sizeof c[4], "-");
        lv_obj_t *badge = ui_label(r, x->short_name, T5F_LABEL, 0xffffff);
        lv_obj_set_style_bg_color(badge, lv_color_hex(x->num == m->my_num ? 0x1f3fd6 : 0x6e695f), 0);
        lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
        lv_obj_set_style_pad_hor(badge, PT(3), 0);
        lv_obj_set_style_radius(badge, PT(3), 0);
        lv_obj_set_width(badge, PT(40));
        lv_obj_set_style_text_align(badge, LV_TEXT_ALIGN_CENTER, 0);
        for (int k = 0; k < 5; k++) {
            lv_obj_t *l = ui_label(r, c[k], k ? T5F_META : T5F_BODY, k ? C_INK2 : C_INK);
            lv_obj_set_width(l, PT(W[k] - (k == 0 ? 46 : 0)));
            lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
        }
    }
    if (!n) ui_label(G.nodes, "No nodes yet.", T5F_BODY, C_INK2);
}

/* ---- Map: Web Mercator, with map tiles from the microSD card when there are any -------------------
 * Tiles live at /sd/maps/<style>/<z>/<x>/<y>.png (the usual XYZ layout; tools/maptiles.py makes them)
 * with the source's credit in /sd/maps/<style>/credit.txt. They're decoded a couple at a time from a
 * timer (never inside a draw), kept in a small PSRAM cache, and drawn 1:1 in screen pixels. Without
 * tiles the map is a plain grid with distance rings. Drag to pan; + and - zoom; Center goes home. */
#define TILE 256
#define TCACHE 24
#define MAP_STYLE "/sd/maps/usgs-topo"
typedef struct { int z, x, y; lv_draw_buf_t *buf; uint32_t used; bool missing; } tile_t;
static PSRAM_BSS struct {
    double cx, cy;                 /* view center, in world pixels at zoom z */
    int z, zmin, zmax;             /* zmax 0: no tiles on the card */
    bool placed;                   /* centered on the nodes yet */
    tile_t t[TCACHE];
    uint32_t clock;
    int want[16][3], nwant;
    char credit[96];
    lv_obj_t *zin, *zout, *home;
    int32_t drag_x, drag_y;
} MP;

static double world(int z) { return (double)TILE * (double)(1u << z); }
static void ll_to_px(int32_t lat_i, int32_t lon_i, int z, double *x, double *y)
{
    double lat = lat_i * 1e-7 * M_PI / 180, lon = lon_i * 1e-7;
    if (lat > 1.4844) lat = 1.4844;
    if (lat < -1.4844) lat = -1.4844;
    *x = (lon + 180.0) / 360.0 * world(z);
    *y = (1.0 - log(tan(lat) + 1.0 / cos(lat)) / M_PI) / 2.0 * world(z);
}
static double px_lat(double y, int z) { double n = M_PI - 2.0 * M_PI * y / world(z); return 180.0 / M_PI * atan(sinh(n)); }
static void map_probe_zooms(void)
{
    MP.zmin = 0; MP.zmax = 0;
    for (int z = 18; z >= 1; z--) {
        char p[80], real[200];
        snprintf(p, sizeof p, MAP_STYLE "/%d", z);
        plat_path(p, real, sizeof real);
        struct stat st;
        if (stat(real, &st) == 0 && S_ISDIR(st.st_mode)) { if (!MP.zmax) MP.zmax = z; MP.zmin = z; }
    }
    MP.credit[0] = 0;
    char real[200];
    plat_path(MAP_STYLE "/credit.txt", real, sizeof real);
    FILE *f = fopen(real, "r");
    if (f) {
        if (fgets(MP.credit, sizeof MP.credit, f)) MP.credit[strcspn(MP.credit, "\r\n")] = 0;
        fclose(f);
    }
}
static tile_t *tile_find(int z, int x, int y)
{
    for (int i = 0; i < TCACHE; i++) if (MP.t[i].z == z && MP.t[i].x == x && MP.t[i].y == y && (MP.t[i].buf || MP.t[i].missing)) return &MP.t[i];
    return NULL;
}
/* one PNG tile -> an RGB565 draw buffer */
/* One tile -> an RGB565 draw buffer. By its first bytes, not its name: USGS sends JPEG, though the
 * usual layout names every tile .png. */
static lv_draw_buf_t *tile_load(int z, int x, int y)
{
    char p[96], err[64];
    snprintf(p, sizeof p, MAP_STYLE "/%d/%d/%d.png", z, x, y);
    uint16_t *rgb = NULL;
    int w = 0, h = 0;
    if (!picio_decode(p, &rgb, &w, &h, err, sizeof err)) return NULL;
    lv_draw_buf_t *b = NULL;
    if (w == TILE && h == TILE) b = lv_draw_buf_create(TILE, TILE, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
    if (b) for (int yy = 0; yy < TILE; yy++) memcpy(b->data + yy * b->header.stride, rgb + (size_t)yy * TILE, TILE * 2);
    free(rgb);
    return b;
}
static void tiles_service(void)            /* from the window's timer: decode a couple of wanted tiles */
{
    int done = 0;
    for (int k = 0; k < MP.nwant && done < 2; k++) {
        int z = MP.want[k][0], x = MP.want[k][1], y = MP.want[k][2];
        if (tile_find(z, x, y)) continue;
        tile_t *slot = &MP.t[0];
        for (int i = 0; i < TCACHE; i++) {
            if (!MP.t[i].buf && !MP.t[i].missing) { slot = &MP.t[i]; break; }
            if (MP.t[i].used < slot->used) slot = &MP.t[i];
        }
        if (slot->buf) lv_draw_buf_destroy(slot->buf);
        slot->buf = tile_load(z, x, y);
        slot->z = z; slot->x = x; slot->y = y;
        slot->missing = !slot->buf;
        slot->used = ++MP.clock;
        done++;
    }
    MP.nwant = 0;
    if (done && G.map) lv_obj_invalidate(G.map);
}
static void tiles_free(void)
{
    for (int i = 0; i < TCACHE; i++) if (MP.t[i].buf) lv_draw_buf_destroy(MP.t[i].buf);
    memset(MP.t, 0, sizeof MP.t);
}
/* where to look first: fit every node with a position */
static void map_place(const mesh_t *m)
{
    int32_t la1 = 0, la2 = 0, lo1 = 0, lo2 = 0;
    int n = 0;
    /* a fixed home (console: set map_lat / map_lon, in 1e-4 degrees) wins over the nodes: for
     * looking at a card's tiles of somewhere else */
    int hl = plat_setting_get("map_lat", 0), ho = plat_setting_get("map_lon", 0);
    if (hl || ho) { la1 = la2 = hl * 1000; lo1 = lo2 = ho * 1000; n = 1; }
    for (int i = 0; i < m->nnodes && !(hl || ho); i++) {
        const mesh_node_t *x = &m->nodes[i];
        if (!x->has_pos) continue;
        if (!n++) { la1 = la2 = x->lat_i; lo1 = lo2 = x->lon_i; }
        la1 = LV_MIN(la1, x->lat_i); la2 = LV_MAX(la2, x->lat_i); lo1 = LV_MIN(lo1, x->lon_i); lo2 = LV_MAX(lo2, x->lon_i);
    }
    if (!n) return;
    int w = lv_obj_get_width(G.map), h = lv_obj_get_height(G.map);
    int ztop = MP.zmax ? MP.zmax : 16, zbot = MP.zmax ? MP.zmin : 3;
    MP.z = zbot;
    for (int z = ztop; z >= zbot; z--) {
        double x1, y1, x2, y2;
        ll_to_px(la2, lo1, z, &x1, &y1);
        ll_to_px(la1, lo2, z, &x2, &y2);
        if (x2 - x1 < w * 0.7 && y2 - y1 < h * 0.7) { MP.z = z; break; }
    }
    double x1, y1, x2, y2;
    ll_to_px(la2, lo1, MP.z, &x1, &y1);
    ll_to_px(la1, lo2, MP.z, &x2, &y2);
    MP.cx = (x1 + x2) / 2; MP.cy = (y1 + y2) / 2;
    MP.placed = true;
}
static void map_zoom(int dz)
{
    int lo = MP.zmax ? MP.zmin : 2, hi = MP.zmax ? MP.zmax : 18;
    int nz = LV_CLAMP(lo, MP.z + dz, hi);
    if (nz == MP.z) { plat_sound("alert"); return; }
    double f = nz > MP.z ? (double)(1 << (nz - MP.z)) : 1.0 / (1 << (MP.z - nz));
    MP.cx *= f; MP.cy *= f; MP.z = nz;
    lv_obj_invalidate(G.map);
}
static void on_zin(lv_event_t *e) { (void)e; map_zoom(1); }
static void on_zout(lv_event_t *e) { (void)e; map_zoom(-1); }
/* Center: back to this node (at this zoom), or to all the nodes while it has no position yet */
static void on_home(lv_event_t *e)
{
    (void)e;
    mesh_lock();
    const mesh_t *m = mesh_get();
    const mesh_node_t *me = mesh_node(m, m->my_num);
    if (me && me->has_pos) {
        if (MP.z <= 0) MP.z = MP.zmax ? MP.zmax : 13;
        ll_to_px(me->lat_i, me->lon_i, MP.z, &MP.cx, &MP.cy);
        MP.placed = true;
    } else map_place(m);
    mesh_unlock();
    lv_obj_invalidate(G.map);
}
static void map_input(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSING) {
        lv_point_t v;
        lv_indev_get_vect(lv_indev_active(), &v);
        if (v.x || v.y) { MP.cx -= v.x; MP.cy -= v.y; lv_obj_invalidate(G.map); }
    }
}
static int text_w(const char *s, int font)
{
    lv_text_attributes_t at = { 0 };
    return lv_text_get_width(s, (uint32_t)strlen(s), ui_font(font), &at);
}
static void draw_text(lv_layer_t *l, const char *s, int font, uint32_t col, int x1, int y1, int x2, int y2, lv_text_align_t al)
{
    lv_draw_label_dsc_t t;
    lv_draw_label_dsc_init(&t);
    t.text = s;
    t.text_local = 1;
    t.font = ui_font(font);
    t.color = lv_color_hex(col);
    t.align = al;
    lv_area_t a = { x1, y1, x2, y2 };
    lv_draw_label(l, &t, &a);
}
static void map_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    mesh_lock();
    const mesh_t *m = mesh_get();
    if (!MP.placed) map_place(m);
    lv_draw_rect_dsc_t bg;
    lv_draw_rect_dsc_init(&bg);
    bg.bg_color = lv_color_hex(0xf4f4ee);
    lv_draw_rect(l, &bg, &a);
    int w = a.x2 - a.x1 + 1, h = a.y2 - a.y1 + 1;
    if (!MP.placed) {
        draw_text(l, "No node has shared a position yet.", T5F_BODY, C_INK2, a.x1, (a.y1 + a.y2) / 2 - PT(8), a.x2, (a.y1 + a.y2) / 2 + PT(8), LV_TEXT_ALIGN_CENTER);
        mesh_unlock();
        return;
    }
    double ox = MP.cx - w / 2.0, oy = MP.cy - h / 2.0;          /* world pixel at the top-left corner */
    /* tiles */
    bool any_tile = false;
    if (MP.zmax) {
        int n = 1 << MP.z;
        int tx1 = (int)floor(ox / TILE), ty1 = (int)floor(oy / TILE), tx2 = (int)floor((ox + w) / TILE), ty2 = (int)floor((oy + h) / TILE);
        MP.nwant = 0;
        for (int ty = ty1; ty <= ty2; ty++)
            for (int tx = tx1; tx <= tx2; tx++) {
                if (ty < 0 || ty >= n) continue;
                int wx = ((tx % n) + n) % n;
                tile_t *t = tile_find(MP.z, wx, ty);
                int sx = a.x1 + (int)lround(tx * TILE - ox), sy = a.y1 + (int)lround(ty * TILE - oy);
                if (t && t->buf) {
                    lv_draw_image_dsc_t d;
                    lv_draw_image_dsc_init(&d);
                    d.src = t->buf;
                    lv_area_t ta = { sx, sy, sx + TILE - 1, sy + TILE - 1 };
                    lv_draw_image(l, &d, &ta);
                    t->used = ++MP.clock;
                    any_tile = true;
                } else if (!t && MP.nwant < 16) {
                    MP.want[MP.nwant][0] = MP.z; MP.want[MP.nwant][1] = wx; MP.want[MP.nwant][2] = ty; MP.nwant++;
                }
            }
    }
    /* meters per pixel here, for the scale bar and the rings */
    double lat = px_lat(MP.cy, MP.z), mpp = 156543.03392 * cos(lat * M_PI / 180) / (double)(1u << MP.z);
    if (!any_tile) {                                              /* no map: a light grid */
        lv_draw_line_dsc_t ln;
        lv_draw_line_dsc_init(&ln);
        ln.color = lv_color_hex(0xdcdce6);
        ln.width = 1;
        int step = PT(40);
        for (int x = a.x1 + (int)(fmod(-ox, step) + step) % step; x <= a.x2; x += step) { ln.p1 = (lv_point_precise_t){ x, a.y1 }; ln.p2 = (lv_point_precise_t){ x, a.y2 }; lv_draw_line(l, &ln); }
        for (int y = a.y1 + (int)(fmod(-oy, step) + step) % step; y <= a.y2; y += step) { ln.p1 = (lv_point_precise_t){ a.x1, y }; ln.p2 = (lv_point_precise_t){ a.x2, y }; lv_draw_line(l, &ln); }
    }
    /* nodes */
    for (int i = 0; i < m->nnodes; i++) {
        const mesh_node_t *x = &m->nodes[i];
        if (!x->has_pos) continue;
        double wx, wy;
        ll_to_px(x->lat_i, x->lon_i, MP.z, &wx, &wy);
        int px = a.x1 + (int)lround(wx - ox), py = a.y1 + (int)lround(wy - oy);
        if (px < a.x1 - PT(40) || px > a.x2 + PT(40) || py < a.y1 - PT(20) || py > a.y2 + PT(20)) continue;
        bool mine = x->num == m->my_num;
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.bg_color = lv_color_hex(mine ? 0x1f3fd6 : 0x7b3fa8);
        d.radius = LV_RADIUS_CIRCLE;
        d.border_color = lv_color_hex(0xffffff);
        d.border_width = LV_MAX(1, PT(1));
        int r = PT(mine ? 6 : 5);
        lv_area_t da = { px - r, py - r, px + r, py + r };
        lv_draw_rect(l, &d, &da);
        int tw = PT(6) + text_w(x->short_name, T5F_LABEL);
        lv_draw_rect_dsc_t lb;
        lv_draw_rect_dsc_init(&lb);
        lb.bg_color = lv_color_hex(0xffffff);
        lb.bg_opa = LV_OPA_80;
        lb.radius = PT(3);
        lv_area_t la = { px + r + PT(2), py - PT(8), px + r + PT(2) + tw, py + PT(8) };
        lv_draw_rect(l, &lb, &la);
        draw_text(l, x->short_name, T5F_LABEL, C_INK, la.x1 + PT(3), la.y1 + PT(1), la.x2, la.y2, LV_TEXT_ALIGN_LEFT);
    }
    /* scale bar: the largest tidy distance under 120 pt */
    static const double NICE[] = { 10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000, 50000, 100000, 200000, 500000, 1000000 };
    double meters = NICE[0];
    for (size_t k = 0; k < sizeof NICE / sizeof NICE[0]; k++) if (NICE[k] / mpp <= PT(120)) meters = NICE[k];
    int bw = (int)lround(meters / mpp), bx = a.x1 + PT(10), by = a.y2 - PT(12);
    lv_draw_rect_dsc_t sb;
    lv_draw_rect_dsc_init(&sb);
    sb.bg_color = lv_color_hex(0xffffff);
    sb.bg_opa = LV_OPA_80;
    lv_area_t sba = { bx - PT(4), by - PT(16), bx + bw + PT(4), by + PT(5) };
    lv_draw_rect(l, &sb, &sba);
    sb.bg_color = lv_color_hex(C_INK);
    sb.bg_opa = LV_OPA_COVER;
    lv_area_t bar = { bx, by, bx + bw, by + LV_MAX(1, PT(2)) };
    lv_draw_rect(l, &sb, &bar);
    char s[24];
    if (meters < 1000) snprintf(s, sizeof s, "%d m", (int)meters); else snprintf(s, sizeof s, "%d km", (int)(meters / 1000));
    draw_text(l, s, T5F_META, C_INK, bx, by - PT(15), bx + PT(120), by, LV_TEXT_ALIGN_LEFT);
    if (any_tile && MP.credit[0]) {
        int cw = text_w(MP.credit, T5F_META);
        lv_area_t ca = { a.x2 - cw - PT(8), a.y2 - PT(15), a.x2, a.y2 };
        lv_draw_rect_dsc_t cb;
        lv_draw_rect_dsc_init(&cb);
        cb.bg_color = lv_color_hex(0xffffff);
        cb.bg_opa = LV_OPA_80;
        lv_draw_rect(l, &cb, &ca);
        draw_text(l, MP.credit, T5F_META, C_INK2, ca.x1 + PT(4), ca.y1 + PT(1), ca.x2, ca.y2, LV_TEXT_ALIGN_LEFT);
    } else if (!MP.zmax) {
        draw_text(l, "No map tiles on the card: Map > Download Maps", T5F_META, C_INK2, a.x1, a.y2 - PT(15), a.x2 - PT(8), a.y2, LV_TEXT_ALIGN_RIGHT);
    }
    mesh_unlock();
}
static lv_obj_t *map_btn(lv_obj_t *parent, const char *text, lv_event_cb_t cb)
{
    lv_obj_t *b = ui_button(parent, text, false, cb, NULL);
    lv_obj_set_style_min_width(b, PT(30), 0);
    return b;
}
static void map_build(lv_obj_t *pane)
{
    memset(&MP, 0, sizeof MP);
    map_probe_zooms();
    G.map = lv_obj_create(pane);
    lv_obj_remove_style_all(G.map);
    lv_obj_set_size(G.map, LV_PCT(100), LV_PCT(100));
    lv_obj_add_flag(G.map, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(G.map, map_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(G.map, map_input, LV_EVENT_PRESSING, NULL);
    lv_obj_t *ctl = lv_obj_create(G.map);
    lv_obj_remove_style_all(ctl);
    lv_obj_set_size(ctl, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    ui_flex(ctl, LV_FLEX_FLOW_COLUMN, 6, 0);
    lv_obj_align(ctl, LV_ALIGN_TOP_RIGHT, -PT(8), PT(8));
    MP.zin = map_btn(ctl, "+", on_zin);
    MP.zout = map_btn(ctl, "-", on_zout);
    MP.home = map_btn(ctl, "Center", on_home);
    wm_help(MP.home, "Center", "Moves the map back so every node with a position fits.");
}

/* ---- the window --------------------------------------------------------------------------------------- */
/* "GPS: 3D fix, 9 satellites · 39.74120° N, 104.99010° W · 2 min ago", or where else the position came from */
static void gps_text(const mesh_t *m, char *b, size_t n)
{
    const mesh_node_t *me = m->state == MESH_READY ? mesh_node(m, m->my_num) : NULL;
    if (!me) { b[0] = 0; return; }
    if (!me->has_pos) { snprintf(b, n, "GPS: no fix yet (outdoors, a GPS takes a few minutes; or the phone can share its position)"); return; }
    uint32_t now = plat_unix_time(), age = now > me->pos_time ? now - me->pos_time : 0;
    char where[64], when[24], how[48];
    double la = me->lat_i * 1e-7, lo = me->lon_i * 1e-7;
    snprintf(where, sizeof where, "%.5f\xc2\xb0 %c, %.5f\xc2\xb0 %c", la < 0 ? -la : la, la < 0 ? 'S' : 'N', lo < 0 ? -lo : lo, lo < 0 ? 'W' : 'E');
    if (age < 90) snprintf(when, sizeof when, "just now");
    else if (age < 5400) snprintf(when, sizeof when, "%lu min ago", (unsigned long)(age / 60));
    else snprintf(when, sizeof when, "%lu h ago", (unsigned long)(age / 3600));
    if (me->loc_source == 3) snprintf(how, sizeof how, "Position from the phone");
    else if (me->loc_source == 1) snprintf(how, sizeof how, "Position set by hand");
    else if (age > 1800) snprintf(how, sizeof how, "GPS: no recent fix, last");
    else {
        const char *fix = me->fix_type >= 3 ? "3D fix" : me->fix_type == 2 ? "2D fix" : "fix";
        if (me->sats > 0) snprintf(how, sizeof how, "GPS: %s, %d satellite%s", fix, me->sats, me->sats == 1 ? "" : "s");
        else snprintf(how, sizeof how, "GPS: %s", fix);
    }
    snprintf(b, n, "%s \xc2\xb7 %s \xc2\xb7 %s", how, where, when);
}
static void paint(void)
{
    mesh_lock();
    const mesh_t *m = mesh_get();
    lv_label_set_text(G.status, m->status);
    char b[64];
    plat_ble_status_t bs;
    plat_ble_bridge_status(&bs);
    if (m->state == MESH_READY) snprintf(b, sizeof b, "%d node%s%s%s%s", m->nnodes, m->nnodes == 1 ? "" : "s", m->firmware[0] ? " \xc2\xb7 firmware " : "",
                                         m->firmware, bs.connected ? " \xc2\xb7 phone connected" : "");
    else b[0] = 0;
    lv_label_set_text(G.count, b);
    char g[200];
    gps_text(m, g, sizeof g);
    lv_label_set_text(G.gps, g);
    if (g[0]) lv_obj_remove_flag(G.gps, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(G.gps, LV_OBJ_FLAG_HIDDEN);
    rebuild_channels(m);
    paint_msgs(m);
    paint_nodes(m);
    if (m->state == MESH_READY) { lv_obj_remove_state(G.send, LV_STATE_DISABLED); }
    else lv_obj_add_state(G.send, LV_STATE_DISABLED);
    mesh_unlock();
    lv_obj_invalidate(G.map);
}
void mapdl_open(double lat, double lon, bool have_centre);   /* apps/mapdl.c */
/* Mesh > Share with the Meshtastic App: the Bluetooth bridge, so the phone app can use this node */
static void act_phone(void *arg)
{
    (void)arg;
    plat_ble_status_t bs;
    plat_ble_bridge_status(&bs);
    char err[96];
    bool on = !bs.on;
    if (!plat_ble_bridge(on, err, sizeof err)) {
        static const char *const ok[] = { "OK" };
        wm_alert_kind(WM_STOP, "Bluetooth didn't start.", err, ok, 1, 0, NULL, NULL);
        on = false;
    } else if (on) {
        static const char *const ok[] = { "OK" };
        wm_alert_kind(WM_NOTE, "The Meshtastic app can use this node now.",
                      "In the app, add a Bluetooth radio and pick \"Bench OS Mesh\". Bench OS stays connected to the node too.", ok, 1, 0, NULL, NULL);
    }
    plat_setting_set("ble_bridge", on);
    G.phone_items[0].checked = on;
}
static void act_download(void *arg)
{
    (void)arg;
    int z = MP.z > 0 ? MP.z : 1;
    double lat = px_lat(MP.cy, z), lon = MP.cx / world(z) * 360.0 - 180.0;
    mapdl_open(lat, lon, MP.placed || MP.cx != 0 || MP.cy != 0);
}
static void tick(lv_timer_t *t)
{
    (void)t;
    /* a map download: new tiles show up as they arrive (every few seconds) and when it's done */
    plat_map_status_t ms;
    plat_maps_status(&ms);
    static uint32_t probe_ms;
    if ((ms.running && plat_ms() - probe_ms > 5000) || (G.dl_running && !ms.running)) {
        probe_ms = plat_ms();
        map_probe_zooms();
        tiles_free();
        lv_obj_invalidate(G.map);
    }
    G.dl_running = ms.running;
    uint32_t v = mesh_version();
    static uint32_t last_min;
    uint32_t min = plat_unix_time() / 60;                  /* "5 min ago" ages */
    plat_ble_status_t bs;
    plat_ble_bridge_status(&bs);
    if (v != G.ver || min != last_min || bs.connected != G.phone_was) { G.ver = v; last_min = min; G.phone_was = bs.connected; paint(); }
    if (MP.nwant) tiles_service();
}
static void closed(wm_win_t *w) { (void)w; if (G.tick) lv_timer_delete(G.tick); tiles_free(); memset(&G, 0, sizeof G); }
static void field_ready(lv_event_t *e) { (void)e; do_send(); }
static void mesh_open(const char *arg)
{
    (void)arg;
    if (G.w) { wm_focus(G.w); return; }
    mesh_start();
    G.items[0] = (wm_item_t){ .label = "Download Maps...", .fn = act_download };
    plat_ble_status_t bs;
    plat_ble_bridge_status(&bs);
    G.phone_items[0] = (wm_item_t){ .label = "Share with the Meshtastic App", .fn = act_phone, .checked = bs.on };
    G.menus[0] = (wm_menu_t){ "Mesh", G.phone_items, 1 };
    G.menus[1] = (wm_menu_t){ "Map", G.items, 1 };
    wm_win_cfg_t c = { .title = "Mesh", .x = -1, .w = 600, .h = 380, .resizable = true, .app_name = "Mesh", .on_close = closed,
                       .menus = G.menus, .menu_count = 2 };
    G.w = wm_window(&c);
    lv_obj_t *col = lv_obj_create(wm_content(G.w));
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, LV_PCT(100), LV_PCT(100));
    ui_flex(col, LV_FLEX_FLOW_COLUMN, 6, 10);
    lv_obj_t *top = box(col, LV_FLEX_FLOW_ROW, 10);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    wm_icon(top, "mesh", 24);
    G.status = ui_label(top, "", T5F_UI, C_INK);
    lv_obj_set_flex_grow(G.status, 1);
    G.count = ui_label(top, "", T5F_META, C_INK2);
    G.gps = ui_label(col, "", T5F_META, C_INK2);          /* this node's GPS: fix, satellites, where */
    lv_obj_set_width(G.gps, LV_PCT(100));
    lv_label_set_long_mode(G.gps, LV_LABEL_LONG_MODE_DOTS);
    static const char *const TABS[] = { "Messages", "Nodes", "Map" };
    lv_obj_t *pane[3];
    ui_tabs(col, TABS, 3, 0, pane);
    /* Messages */
    ui_flex(pane[0], LV_FLEX_FLOW_COLUMN, 6, 8);
    lv_obj_t *slot = ui_labeled(pane[0], "Channel:", 64);
    G.chan = ui_label(slot, "", T5F_BODY, C_INK);           /* replaced by the pop-up once channels arrive */
    G.msgs = ui_scrollview(pane[0], false);
    ui_flex(G.msgs, LV_FLEX_FLOW_COLUMN, 6, 4);
    lv_obj_set_flex_grow(lv_obj_get_parent(G.msgs), 1);
    lv_obj_t *sr = box(pane[0], LV_FLEX_FLOW_ROW, 8);
    lv_obj_set_flex_align(sr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    G.field = ui_field(sr, "", 400);
    lv_obj_set_flex_grow(G.field, 1);
    lv_textarea_set_max_length(G.field, MESH_TEXT_MAX);
    lv_textarea_set_placeholder_text(G.field, "Message");
    lv_obj_add_event_cb(G.field, field_ready, LV_EVENT_READY, NULL);
    lv_group_t *g = lv_group_get_default();
    if (g) { lv_group_add_obj(g, G.field); lv_group_focus_obj(G.field); }
    G.send = ui_button(sr, "Send", true, on_send, NULL);
    /* Nodes */
    ui_flex(pane[1], LV_FLEX_FLOW_COLUMN, 0, 8);
    G.nodes = ui_scrollview(pane[1], false);
    ui_flex(G.nodes, LV_FLEX_FLOW_COLUMN, 2, 4);
    /* Map */
    lv_obj_set_style_pad_all(pane[2], 0, 0);
    map_build(pane[2]);
    G.channel = 0;
    G.ver = mesh_version() - 1;
    paint();
    G.tick = lv_timer_create(tick, 120, NULL);
}
static const app_t MESH = { "mesh", "Mesh", "mesh", mesh_open, true };
/* the bridge, if it was on, comes back once the C6 (which has the radio) is up */
static void ble_boot(lv_timer_t *t)
{
    static int tries;
    plat_wifi_status_t ws;
    plat_wifi_status(&ws);
    char err[96];
    if (ws.state != PW_OFF && ws.state != PW_STARTING) { plat_ble_bridge(true, err, sizeof err); lv_timer_delete(t); }
    else if (++tries > 60) lv_timer_delete(t);
}
void app_mesh_register(void)
{
    app_register(&MESH);
    static bool once;
    if (!once && plat_setting_get("ble_bridge", 0)) lv_timer_create(ble_boot, 2000, NULL);
    once = true;
}
