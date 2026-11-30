// Mesh service: a Meshtastic node over USB serial (see mesh.h). Portable: plat.h only.
//
// Field numbers (Meshtastic's public docs, checked against a real node's frames, 2026-11-29):
//   ToRadio:   packet 1, want_config_id 3, heartbeat 7
//   FromRadio: packet 2, my_info 3, node_info 4, config_complete_id 7, rebooted 8, channel 10, metadata 13
//   MeshPacket: from 1 (fixed32), to 2 (fixed32), channel 3, decoded 4, id 6 (fixed32), rx_time 7 (fixed32),
//               rx_snr 8 (float), hop_limit 9, want_ack 10, rx_rssi 12, hop_start 15
//   Data: portnum 1, payload 2, request_id 6 (fixed32)
//   NodeInfo: num 1, user 2, position 3, snr 4 (float), last_heard 5 (fixed32), device_metrics 6, hops_away 9
//   User: id 1, long_name 2, short_name 3, hw_model 5, role 7
//   Position: latitude_i 1 (sfixed32), longitude_i 2 (sfixed32), altitude 3
//   Telemetry: device_metrics 2 {battery 1, voltage 2, chan util 3, air util 4, uptime 5},
//              environment_metrics 3 {temperature 1, humidity 2, pressure 3} (floats)
//   Channel: index 1, settings 2 {name 3}, role 3.  MyNodeInfo: my_node_num 1.  DeviceMetadata: firmware 1
//   Ports: text 1, position 3, nodeinfo 4, routing 5, telemetry 67.  Routing: error_reason 3 (0 = none)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "t5desk/mesh.h"
#include "t5desk/pb.h"
#include "t5desk/plat.h"

enum { PORT_TEXT = 1, PORT_POSITION = 3, PORT_NODEINFO = 4, PORT_ROUTING = 5, PORT_TELEMETRY = 67 };
#define HEARTBEAT_MS 60000
#define CONFIG_RETRY_MS 15000
#define HOP_LIMIT 3

static mesh_t *M;                       /* PSRAM */
static plat_sem_t *s_mtx;
static volatile uint32_t s_ver;
static uint32_t s_config_id;
static bool s_open;
typedef struct { int channel; uint32_t to, id; char text[MESH_TEXT_MAX + 1]; } out_t;
static out_t s_out[4];
static int s_nout;
/* Another client of the node (the Bluetooth bridge): every FromRadio frame goes to its tap, and its
 * ToRadio frames queue here for the service thread, the one writer of the serial link. */
static mesh_tap_fn s_tap;
#define RAWQ 8
typedef struct { uint16_t n; uint8_t b[512]; } raw_t;
static raw_t *s_raw;                    /* RAWQ of them, PSRAM */
static int s_raw_h, s_raw_t;
void mesh_set_tap(mesh_tap_fn fn) { s_tap = fn; }
static void phone_toradio(const uint8_t *pb, size_t n);
bool mesh_send_raw(const uint8_t *pb, size_t n)
{
    if (!M || !s_raw || !n || n > sizeof s_raw[0].b) return false;
    mesh_lock();
    phone_toradio(pb, n);
    bool ok = (s_raw_h + 1) % RAWQ != s_raw_t;
    if (ok) { s_raw[s_raw_h].n = (uint16_t)n; memcpy(s_raw[s_raw_h].b, pb, n); s_raw_h = (s_raw_h + 1) % RAWQ; }
    mesh_unlock();
    return ok;
}
bool mesh_link_open(void) { return s_open; }

void mesh_lock(void) { plat_sem_take(s_mtx, -1); }
void mesh_unlock(void) { plat_sem_give(s_mtx); }
const mesh_t *mesh_get(void) { return M; }
uint32_t mesh_version(void) { return s_ver; }
static void changed(void) { s_ver++; }

/* ---- framing ------------------------------------------------------------------------------- */
int mesh_framer_feed(mesh_framer_t *f, uint8_t c)
{
    switch (f->st) {
    case 0: if (c == 0x94) f->st = 1; return -1;                       /* other bytes: the node's debug text */
    case 1: f->st = c == 0xC3 ? 2 : c == 0x94 ? 1 : 0; return -1;
    case 2: f->len = c << 8; f->st = 3; return -1;
    case 3:
        f->len |= c;
        f->got = 0;
        f->st = f->len == 0 || f->len > (int)sizeof f->buf ? 0 : 4;      /* over 512: a corrupt header */
        return -1;
    default:
        f->buf[f->got++] = c;
        if (f->got < f->len) return -1;
        f->st = 0;
        return f->len;
    }
}
size_t mesh_frame(uint8_t *out, size_t cap, const uint8_t *payload, size_t n)
{
    if (n > 512 || cap < n + 4) return 0;
    out[0] = 0x94; out[1] = 0xC3; out[2] = (uint8_t)(n >> 8); out[3] = (uint8_t)n;
    memcpy(out + 4, payload, n);
    return n + 4;
}
static void send_toradio(const uint8_t *p, size_t n)
{
    uint8_t f[520];
    size_t k = mesh_frame(f, sizeof f, p, n);
    if (k) plat_usbser_write(f, k);
}

/* ---- the tables ---------------------------------------------------------------------------- */
static mesh_node_t *node_get(uint32_t num, bool make)
{
    for (int i = 0; i < M->nnodes; i++) if (M->nodes[i].num == num) return &M->nodes[i];
    if (!make || !num || num == MESH_BROADCAST) return NULL;
    mesh_node_t *n;
    if (M->nnodes < MESH_MAX_NODES) n = &M->nodes[M->nnodes++];
    else {                                                     /* full: reuse the longest unheard */
        n = &M->nodes[0];
        for (int i = 1; i < M->nnodes; i++) if (M->nodes[i].last_heard < n->last_heard && M->nodes[i].num != M->my_num) n = &M->nodes[i];
    }
    memset(n, 0, sizeof *n);
    n->num = num;
    n->hops = -1;
    n->battery = -1;
    snprintf(n->id, sizeof n->id, "!%08lx", (unsigned long)num);
    snprintf(n->short_name, sizeof n->short_name, "%04lx", (unsigned long)(num & 0xffff));
    return n;
}
const mesh_node_t *mesh_node(const mesh_t *m, uint32_t num)
{
    for (int i = 0; i < m->nnodes; i++) if (m->nodes[i].num == num) return &m->nodes[i];
    return NULL;
}
const char *mesh_channel_name(const mesh_t *m, int index)
{
    static char b[20];
    for (int i = 0; i < m->nchannels; i++) if (m->channels[i].index == index) {
        if (m->channels[i].name[0]) return m->channels[i].name;
        return m->channels[i].role == 1 ? "Primary" : (snprintf(b, sizeof b, "Channel %d", index), b);
    }
    snprintf(b, sizeof b, "Channel %d", index);
    return b;
}
static mesh_msg_t *msg_add(void)
{
    if (M->nmsgs == MESH_MAX_MSGS) { memmove(&M->msgs[0], &M->msgs[1], sizeof M->msgs[0] * (MESH_MAX_MSGS - 1)); M->nmsgs--; }
    mesh_msg_t *m = &M->msgs[M->nmsgs++];
    memset(m, 0, sizeof *m);
    return m;
}

/* ---- decoding ------------------------------------------------------------------------------- */
static void parse_user(pb_rd_t r, mesh_node_t *n)
{
    uint32_t f; int wt;
    while (pb_next(&r, &f, &wt)) {
        if (f == 1 && wt == PB_LEN) pb_str(&r, n->id, sizeof n->id);
        else if (f == 2 && wt == PB_LEN) pb_str(&r, n->long_name, sizeof n->long_name);
        else if (f == 3 && wt == PB_LEN) pb_str(&r, n->short_name, sizeof n->short_name);
        else if (f == 5 && wt == PB_VARINT) n->hw_model = (int)pb_varint(&r);
        else if (f == 7 && wt == PB_VARINT) n->role = (int)pb_varint(&r);
        else pb_skip(&r, wt);
    }
}
/* Position: latitude_i 1, longitude_i 2 (sfixed32), altitude 3, time 4 (fixed32), location_source 5,
 * fix_quality 17, fix_type 18, sats_in_view 19 */
static void parse_position(pb_rd_t r, mesh_node_t *n)
{
    uint32_t f; int wt;
    bool lat = false, lon = false;
    int32_t la = 0, lo = 0;
    uint32_t t = 0;
    int sats = -1, fix = -1, src = -1;
    while (pb_next(&r, &f, &wt)) {
        if (f == 1 && wt == PB_FIX32) { la = (int32_t)pb_fix32(&r); lat = true; }
        else if (f == 2 && wt == PB_FIX32) { lo = (int32_t)pb_fix32(&r); lon = true; }
        else if (f == 3 && wt == PB_VARINT) n->alt = (int32_t)pb_varint(&r);
        else if (f == 4 && wt == PB_FIX32) t = pb_fix32(&r);
        else if (f == 5 && wt == PB_VARINT) src = (int)pb_varint(&r);
        else if (f == 18 && wt == PB_VARINT) fix = (int)pb_varint(&r);
        else if (f == 19 && wt == PB_VARINT) sats = (int)pb_varint(&r);
        else pb_skip(&r, wt);
    }
    if (lat && lon && (la || lo)) {
        n->lat_i = la; n->lon_i = lo; n->has_pos = true;
        n->pos_time = t ? t : plat_unix_time();
        if (sats >= 0) n->sats = sats;
        if (fix >= 0) n->fix_type = fix;
        if (src >= 0) n->loc_source = src;
    }
}
static void parse_devmetrics(pb_rd_t r, mesh_node_t *n)
{
    uint32_t f; int wt;
    n->has_dev = true;
    while (pb_next(&r, &f, &wt)) {
        if (f == 1 && wt == PB_VARINT) n->battery = (int)pb_varint(&r);
        else if (f == 2 && wt == PB_FIX32) n->voltage = pb_float(&r);
        else if (f == 3 && wt == PB_FIX32) n->chan_util = pb_float(&r);
        else if (f == 4 && wt == PB_FIX32) n->air_util = pb_float(&r);
        else if (f == 5 && wt == PB_VARINT) n->uptime_s = (uint32_t)pb_varint(&r);
        else pb_skip(&r, wt);
    }
}
static void parse_envmetrics(pb_rd_t r, mesh_node_t *n)
{
    uint32_t f; int wt;
    while (pb_next(&r, &f, &wt)) {
        if (f == 1 && wt == PB_FIX32) { n->temp_c = pb_float(&r); n->has_env = true; }
        else if (f == 2 && wt == PB_FIX32) n->humidity = pb_float(&r);
        else if (f == 3 && wt == PB_FIX32) n->pressure_hpa = pb_float(&r);
        else pb_skip(&r, wt);
    }
}
static void parse_nodeinfo(pb_rd_t r)
{
    uint32_t f; int wt;
    pb_rd_t sub[4];
    bool has[4] = { 0 };
    uint32_t num = 0, heard = 0;
    float snr = 0;
    int hops = -1;
    while (pb_next(&r, &f, &wt)) {
        if (f == 1 && wt == PB_VARINT) num = (uint32_t)pb_varint(&r);
        else if (f == 2 && wt == PB_LEN) { sub[0] = pb_sub(&r, NULL, NULL); has[0] = true; }
        else if (f == 3 && wt == PB_LEN) { sub[1] = pb_sub(&r, NULL, NULL); has[1] = true; }
        else if (f == 4 && wt == PB_FIX32) snr = pb_float(&r);
        else if (f == 5 && wt == PB_FIX32) heard = pb_fix32(&r);
        else if (f == 6 && wt == PB_LEN) { sub[2] = pb_sub(&r, NULL, NULL); has[2] = true; }
        else if (f == 9 && wt == PB_VARINT) hops = (int)pb_varint(&r);
        else pb_skip(&r, wt);
    }
    if (r.err || !num) return;
    mesh_node_t *n = node_get(num, true);
    if (!n) return;
    if (has[0]) parse_user(sub[0], n);
    if (has[1]) parse_position(sub[1], n);
    if (has[2]) parse_devmetrics(sub[2], n);
    if (heard) n->last_heard = heard;
    n->snr = snr;
    if (hops >= 0) n->hops = hops;
}
static void on_routing(uint32_t request_id, pb_rd_t r)
{
    uint32_t f; int wt;
    int err = 0;
    while (pb_next(&r, &f, &wt)) { if (f == 3 && wt == PB_VARINT) err = (int)pb_varint(&r); else pb_skip(&r, wt); }
    for (int i = M->nmsgs - 1; i >= 0; i--)
        if (M->msgs[i].mine && M->msgs[i].id == request_id) { M->msgs[i].ack = err ? -1 : 1; break; }
}
static void parse_packet(pb_rd_t r)
{
    uint32_t f; int wt;
    uint32_t from = 0, to = 0, id = 0, rx_time = 0, port = 0, req = 0;
    int channel = 0, hop_limit = 0, hop_start = 0;
    float snr = 0;
    const uint8_t *pay = NULL;
    size_t paylen = 0;
    bool decoded = false;
    while (pb_next(&r, &f, &wt)) {
        if (f == 1 && wt == PB_FIX32) from = pb_fix32(&r);
        else if (f == 2 && wt == PB_FIX32) to = pb_fix32(&r);
        else if (f == 3 && wt == PB_VARINT) channel = (int)pb_varint(&r);
        else if (f == 4 && wt == PB_LEN) {
            pb_rd_t d = pb_sub(&r, NULL, NULL);
            decoded = true;
            uint32_t g; int dw;
            while (pb_next(&d, &g, &dw)) {
                if (g == 1 && dw == PB_VARINT) port = (uint32_t)pb_varint(&d);
                else if (g == 2 && dw == PB_LEN) pb_sub(&d, &pay, &paylen);
                else if (g == 6 && dw == PB_FIX32) req = pb_fix32(&d);
                else pb_skip(&d, dw);
            }
        }
        else if (f == 6 && wt == PB_FIX32) id = pb_fix32(&r);
        else if (f == 7 && wt == PB_FIX32) rx_time = pb_fix32(&r);
        else if (f == 8 && wt == PB_FIX32) snr = pb_float(&r);
        else if (f == 9 && wt == PB_VARINT) hop_limit = (int)pb_varint(&r);
        else if (f == 15 && wt == PB_VARINT) hop_start = (int)pb_varint(&r);
        else pb_skip(&r, wt);
    }
    if (r.err) { M->bad_frames++; return; }
    M->rx_packets++;
    uint32_t now = plat_unix_time();
    mesh_node_t *n = node_get(from, true);
    if (n && from != M->my_num) {
        n->last_heard = rx_time ? rx_time : now;
        if (snr) n->snr = snr;
        if (hop_start) n->hops = hop_start - hop_limit;
    }
    if (!decoded) return;                                       /* encrypted for someone else */
    pb_rd_t p = pb_rd(pay, paylen);
    switch (port) {
    case PORT_TEXT: {
        mesh_msg_t *m = msg_add();
        m->from = from; m->to = to; m->id = id; m->channel = channel;
        m->time = rx_time ? rx_time : now;
        m->mine = from == M->my_num;
        size_t k = paylen < MESH_TEXT_MAX ? paylen : MESH_TEXT_MAX;
        memcpy(m->text, pay, k);
        m->text[k] = 0;
        break;
    }
    case PORT_POSITION: if (n) parse_position(p, n); break;
    case PORT_NODEINFO: if (n) parse_user(p, n); break;
    case PORT_TELEMETRY:
        if (n) {
            uint32_t g; int tw;
            while (pb_next(&p, &g, &tw)) {
                if (g == 2 && tw == PB_LEN) parse_devmetrics(pb_sub(&p, NULL, NULL), n);
                else if (g == 3 && tw == PB_LEN) parse_envmetrics(pb_sub(&p, NULL, NULL), n);
                else pb_skip(&p, tw);
            }
        }
        break;
    case PORT_ROUTING: if (req) on_routing(req, p); break;
    default: break;
    }
}
static void want_config(void)
{
    s_config_id = (uint32_t)rand() | 1;
    uint8_t b[16];
    pb_wr_t w = pb_wr(b, sizeof b);
    pb_put_varint(&w, 3, s_config_id);
    send_toradio(b, w.n);
}
static void handle_fromradio(const uint8_t *buf, size_t n)
{
    pb_rd_t r = pb_rd(buf, n);
    uint32_t f; int wt;
    M->rx_frames++;
    while (pb_next(&r, &f, &wt)) {
        if (f == 2 && wt == PB_LEN) parse_packet(pb_sub(&r, NULL, NULL));
        else if (f == 3 && wt == PB_LEN) {
            pb_rd_t s = pb_sub(&r, NULL, NULL);
            uint32_t g; int sw;
            while (pb_next(&s, &g, &sw)) { if (g == 1 && sw == PB_VARINT) M->my_num = (uint32_t)pb_varint(&s); else pb_skip(&s, sw); }
        }
        else if (f == 4 && wt == PB_LEN) parse_nodeinfo(pb_sub(&r, NULL, NULL));
        else if (f == 7 && wt == PB_VARINT) {
            if ((uint32_t)pb_varint(&r) == s_config_id) {
                M->state = MESH_READY;
                const mesh_node_t *me = mesh_node(M, M->my_num);
                snprintf(M->status, sizeof M->status, "Connected to %s", me && me->long_name[0] ? me->long_name : "the node");
            }
        }
        else if (f == 8 && wt == PB_VARINT) { pb_varint(&r); M->state = MESH_CONNECTING; want_config(); }   /* the node restarted */
        else if (f == 10 && wt == PB_LEN) {
            pb_rd_t s = pb_sub(&r, NULL, NULL);
            mesh_channel_t c = { 0 };
            uint32_t g; int sw;
            while (pb_next(&s, &g, &sw)) {
                if (g == 1 && sw == PB_VARINT) c.index = (int)pb_varint(&s);
                else if (g == 2 && sw == PB_LEN) {
                    pb_rd_t t = pb_sub(&s, NULL, NULL);
                    uint32_t h; int tw;
                    while (pb_next(&t, &h, &tw)) { if (h == 3 && tw == PB_LEN) pb_str(&t, c.name, sizeof c.name); else pb_skip(&t, tw); }
                }
                else if (g == 3 && sw == PB_VARINT) c.role = (int)pb_varint(&s);
                else pb_skip(&s, sw);
            }
            if (c.index >= 0 && c.index < MESH_MAX_CHANNELS) {
                int k = 0;
                while (k < M->nchannels && M->channels[k].index != c.index) k++;
                if (k == M->nchannels && M->nchannels < MESH_MAX_CHANNELS) M->nchannels++;
                if (k < MESH_MAX_CHANNELS) M->channels[k] = c;
            }
        }
        else if (f == 13 && wt == PB_LEN) {
            pb_rd_t s = pb_sub(&r, NULL, NULL);
            uint32_t g; int sw;
            while (pb_next(&s, &g, &sw)) { if (g == 1 && sw == PB_LEN) pb_str(&s, M->firmware, sizeof M->firmware); else pb_skip(&s, sw); }
        }
        else pb_skip(&r, wt);
    }
    if (r.err) M->bad_frames++;
    changed();
}

/* ---- sending ---------------------------------------------------------------------------------- */
/* What the other client (the phone app) sends: the node doesn't echo it back over serial, so its
 * texts join the message list as ours (their delivery reports come back like ours do), and the
 * position it gives the node is this node's on the map. With mesh_lock held. */
static void phone_toradio(const uint8_t *pb, size_t n)
{
    pb_rd_t r = pb_rd(pb, n);
    uint32_t f; int wt;
    while (pb_next(&r, &f, &wt)) {
        if (f != 1 || wt != PB_LEN) { pb_skip(&r, wt); continue; }    /* ToRadio.packet */
        pb_rd_t k = pb_sub(&r, NULL, NULL);
        uint32_t g; int kw, to = 0, id = 0, port = 0, channel = 0;
        const uint8_t *pay = NULL;
        size_t paylen = 0;
        while (pb_next(&k, &g, &kw)) {
            if (g == 2 && kw == PB_FIX32) to = (int)pb_fix32(&k);
            else if (g == 3 && kw == PB_VARINT) channel = (int)pb_varint(&k);
            else if (g == 6 && kw == PB_FIX32) id = (int)pb_fix32(&k);
            else if (g == 4 && kw == PB_LEN) {
                pb_rd_t d = pb_sub(&k, NULL, NULL);
                uint32_t h; int dw;
                while (pb_next(&d, &h, &dw)) {
                    if (h == 1 && dw == PB_VARINT) port = (int)pb_varint(&d);
                    else if (h == 2 && dw == PB_LEN) pb_sub(&d, &pay, &paylen);
                    else pb_skip(&d, dw);
                }
            } else pb_skip(&k, kw);
        }
        if (k.err || !pay) continue;
        if (port == PORT_TEXT && paylen) {
            mesh_msg_t *m = msg_add();
            m->from = M->my_num; m->to = (uint32_t)to; m->id = (uint32_t)id; m->channel = channel;
            m->time = plat_unix_time();
            m->mine = true;
            size_t c = paylen < MESH_TEXT_MAX ? paylen : MESH_TEXT_MAX;
            memcpy(m->text, pay, c);
            m->text[c] = 0;
            changed();
        } else if (port == PORT_POSITION && M->my_num) {
            mesh_node_t *me = node_get(M->my_num, true);
            if (me) { me->loc_source = 3; me->sats = 0; me->fix_type = 0; parse_position(pb_rd(pay, paylen), me); changed(); }   /* the phone's */
        }
    }
}
bool mesh_send_text(int channel, uint32_t to, const char *text)
{
    size_t n = strlen(text);
    if (!M || !n || n > MESH_TEXT_MAX) return false;
    mesh_lock();
    bool ok = M->state == MESH_READY && s_nout < (int)(sizeof s_out / sizeof s_out[0]);
    if (ok) {
        out_t *o = &s_out[s_nout++];
        o->channel = channel;
        o->to = to;
        o->id = ((uint32_t)rand() << 1) ^ plat_ms();
        snprintf(o->text, sizeof o->text, "%s", text);
        mesh_msg_t *m = msg_add();                   /* shown at once, marked sent */
        m->from = M->my_num; m->to = to; m->id = o->id; m->channel = channel;
        m->time = plat_unix_time();
        m->mine = true;
        snprintf(m->text, sizeof m->text, "%s", text);
        changed();
    }
    mesh_unlock();
    return ok;
}
static void flush_out(void)
{
    out_t o[4];
    mesh_lock();
    int n = s_nout;
    memcpy(o, s_out, sizeof o[0] * n);
    s_nout = 0;
    mesh_unlock();
    for (int i = 0; i < n; i++) {
        uint8_t data[MESH_TEXT_MAX + 16], pkt[MESH_TEXT_MAX + 48], top[MESH_TEXT_MAX + 64];
        pb_wr_t d = pb_wr(data, sizeof data);
        pb_put_varint(&d, 1, PORT_TEXT);
        pb_put_bytes(&d, 2, o[i].text, strlen(o[i].text));
        pb_wr_t p = pb_wr(pkt, sizeof pkt);
        pb_put_fix32(&p, 2, o[i].to);
        if (o[i].channel) pb_put_varint(&p, 3, (uint32_t)o[i].channel);
        pb_put_bytes(&p, 4, data, d.n);
        pb_put_fix32(&p, 6, o[i].id);
        pb_put_varint(&p, 9, HOP_LIMIT);
        pb_put_varint(&p, 10, 1);                    /* want_ack: the node reports delivery */
        pb_wr_t t = pb_wr(top, sizeof top);
        pb_put_bytes(&t, 1, pkt, p.n);
        if (!d.err && !p.err && !t.err) send_toradio(top, t.n);
        /* the other client (the phone app) never hears what we send through the node: hand it a
         * copy, as the node would show its own message (from us, with the time) */
        mesh_tap_fn tap = s_tap;
        if (tap && !p.err) {
            uint8_t own[MESH_TEXT_MAX + 64], fr[MESH_TEXT_MAX + 72];
            pb_wr_t q = pb_wr(own, sizeof own);
            pb_put_fix32(&q, 1, M->my_num);
            pb_put_fix32(&q, 2, o[i].to);
            if (o[i].channel) pb_put_varint(&q, 3, (uint32_t)o[i].channel);
            pb_put_bytes(&q, 4, data, d.n);
            pb_put_fix32(&q, 6, o[i].id);
            pb_put_fix32(&q, 7, plat_unix_time());
            pb_wr_t w = pb_wr(fr, sizeof fr);
            pb_put_bytes(&w, 2, own, q.n);                    /* FromRadio.packet */
            if (!q.err && !w.err) tap(fr, w.n);
        }
    }
}

/* ---- the service thread ----------------------------------------------------------------------- */
static void service(void *arg)
{
    (void)arg;
    mesh_framer_t *fr = plat_realloc(NULL, sizeof *fr);
    memset(fr, 0, sizeof *fr);
    uint32_t last_beat = 0, asked = 0, last_check = 0;
    for (;;) {
        if (!s_open) {
            if (!plat_usbser_present() || !plat_usbser_open(115200)) {
                mesh_lock();
                if (M->state != MESH_NONE || !M->status[0]) {
                    M->state = MESH_NONE;
                    M->nnodes = M->nchannels = 0;
                    snprintf(M->status, sizeof M->status, "Plug a Meshtastic node into the USB-A port.");
                    changed();
                }
                mesh_unlock();
                plat_sleep_ms(1000);
                continue;
            }
            s_open = true;
            memset(fr, 0, sizeof *fr);
            uint8_t wake[32];
            memset(wake, 0xC3, sizeof wake);         /* resync bytes before the first frame */
            plat_usbser_write(wake, sizeof wake);
            plat_sleep_ms(100);
            mesh_lock();
            M->state = MESH_CONNECTING;
            snprintf(M->status, sizeof M->status, "Reading the node's list...");
            want_config();
            changed();
            mesh_unlock();
            asked = last_beat = plat_ms();
        }
        uint8_t buf[256];
        int n = plat_usbser_read(buf, sizeof buf, 200);
        uint32_t now = plat_ms();
        if (n < 0 || (now - last_check > 1000 && !plat_usbser_present())) {     /* unplugged */
            plat_usbser_close();
            s_open = false;
            continue;
        }
        if (now - last_check > 1000) last_check = now;
        for (int i = 0; i < n; i++) {
            int len = mesh_framer_feed(fr, buf[i]);
            if (len > 0) {
                mesh_lock(); handle_fromradio(fr->buf, (size_t)len); mesh_unlock();
                mesh_tap_fn tap = s_tap;
                if (tap) tap(fr->buf, (size_t)len);
            }
        }
        if (s_nout) flush_out();
        for (;;) {                                   /* the other client's ToRadio frames */
            raw_t r;
            mesh_lock();
            bool have = s_raw && s_raw_t != s_raw_h;
            if (have) { r = s_raw[s_raw_t]; s_raw_t = (s_raw_t + 1) % RAWQ; }
            mesh_unlock();
            if (!have) break;
            send_toradio(r.b, r.n);
        }
        if (now - last_beat > HEARTBEAT_MS) {        /* ToRadio.heartbeat: keeps the serial link alive */
            uint8_t b[4];
            pb_wr_t w = pb_wr(b, sizeof b);
            pb_put_bytes(&w, 7, NULL, 0);
            send_toradio(b, w.n);
            last_beat = now;
        }
        if (M->state == MESH_CONNECTING && now - asked > CONFIG_RETRY_MS) { mesh_lock(); want_config(); mesh_unlock(); asked = now; }
    }
}
void mesh_test_feed(const uint8_t *buf, size_t n, uint32_t config_id)
{
    if (!M) { M = calloc(1, sizeof *M); }
    s_config_id = config_id;
    handle_fromradio(buf, n);
}
void mesh_start(void)
{
    if (M) return;
    M = plat_realloc(NULL, sizeof *M);
    memset(M, 0, sizeof *M);
    s_mtx = plat_sem_new();
    plat_sem_give(s_mtx);
    s_raw = plat_realloc(NULL, sizeof *s_raw * RAWQ);
    srand(plat_ms() ^ 0x5eed);
    plat_thread(service, NULL, 8, "mesh");
}
