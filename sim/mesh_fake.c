// A pretend Meshtastic node on the simulator's USB serial port: answers want_config_id with the
// same kinds of frames a real node sent (my_info, metadata, node_info, channels, config
// complete), acknowledges texts it's given, and now and then passes on a message from another
// node. Names and places are made up.
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "t5desk/mesh.h"
#include "t5desk/pb.h"
#include "t5desk/plat.h"

uint32_t sim_ms(void);
static pthread_mutex_t s_mx = PTHREAD_MUTEX_INITIALIZER;
static uint8_t s_q[16384];
static size_t s_qh, s_qt;                 /* bytes waiting for the host to read */
static bool s_open, s_plugged = true;
static mesh_framer_t s_fr;
static uint32_t s_next_chat, s_reply_at, s_reply_to_id;
static int s_chat;

#define ME 0x5eed0001u
typedef struct { uint32_t num; const char *id, *lng, *shrt; int hw; int32_t lat, lon; int batt; float temp; } fake_node_t;
static const fake_node_t NODES[] = {
    { ME,          "!5eed0001", "Bench Tab5 Node", "BNCH", 43, 515007000, -1246000, 101, 0 },
    { 0x5eed00a2u, "!5eed00a2", "Hilltop Relay",   "HILL", 9,  515102000, -1371000, 87, 0 },
    { 0x5eed00b3u, "!5eed00b3", "Garden Sensor",   "GRDN", 43, 514930000, -1180000, 64, 18.5f },
    { 0x5eed00c4u, "!5eed00c4", "Kayak Club",      "KYAK", 12, 514872000, -1302000, 41, 0 },
};

static void push(const uint8_t *payload, size_t n)
{
    uint8_t f[600];
    size_t k = mesh_frame(f, sizeof f, payload, n);
    pthread_mutex_lock(&s_mx);
    for (size_t i = 0; i < k; i++) { s_q[s_qt] = f[i]; s_qt = (s_qt + 1) % sizeof s_q; }
    pthread_mutex_unlock(&s_mx);
}
static void push_text(const char *s) { pthread_mutex_lock(&s_mx); while (*s) { s_q[s_qt] = (uint8_t)*s++; s_qt = (s_qt + 1) % sizeof s_q; } pthread_mutex_unlock(&s_mx); }

static void fromradio_packet(uint32_t from, uint32_t to, int port, const uint8_t *pay, size_t paylen, uint32_t request_id, uint32_t id)
{
    uint8_t data[300], pkt[400], top[420];
    pb_wr_t d = pb_wr(data, sizeof data);
    pb_put_varint(&d, 1, (uint32_t)port);
    pb_put_bytes(&d, 2, pay, paylen);
    if (request_id) pb_put_fix32(&d, 6, request_id);
    pb_wr_t p = pb_wr(pkt, sizeof pkt);
    pb_put_fix32(&p, 1, from);
    pb_put_fix32(&p, 2, to);
    pb_put_bytes(&p, 4, data, d.n);
    pb_put_fix32(&p, 6, id);
    pb_put_fix32(&p, 7, plat_unix_time());
    float snr = 6.25f;
    uint32_t sb;
    memcpy(&sb, &snr, 4);
    pb_put_fix32(&p, 8, sb);
    pb_put_varint(&p, 9, 2);
    pb_put_varint(&p, 15, 3);
    pb_wr_t t = pb_wr(top, sizeof top);
    pb_put_bytes(&t, 2, pkt, p.n);
    push(top, t.n);
}
static void send_config(uint32_t id)
{
    uint8_t a[300], b[300], c[300];
    pb_wr_t w = pb_wr(a, sizeof a), s;
    push_text("INFO  | ??:??:?? 12 [SerialConsole] Client wants config\r\n");   /* debug text between frames */
    s = pb_wr(b, sizeof b); pb_put_varint(&s, 1, ME); pb_put_varint(&s, 8, 3);
    pb_put_bytes(&w, 3, b, s.n); push(a, w.n);
    w = pb_wr(a, sizeof a); s = pb_wr(b, sizeof b); pb_put_bytes(&s, 1, "2.5.0.sim", 9); pb_put_varint(&s, 2, 22);
    pb_put_bytes(&w, 13, b, s.n); push(a, w.n);
    for (size_t i = 0; i < sizeof NODES / sizeof NODES[0]; i++) {
        const fake_node_t *n = &NODES[i];
        pb_wr_t u = pb_wr(c, sizeof c);
        pb_put_bytes(&u, 1, n->id, strlen(n->id));
        pb_put_bytes(&u, 2, n->lng, strlen(n->lng));
        pb_put_bytes(&u, 3, n->shrt, strlen(n->shrt));
        pb_put_varint(&u, 5, (uint32_t)n->hw);
        uint8_t pos[40], dm[40], ni[300];
        pb_wr_t ps = pb_wr(pos, sizeof pos);
        pb_put_fix32(&ps, 1, (uint32_t)n->lat);
        pb_put_fix32(&ps, 2, (uint32_t)n->lon);
        pb_put_varint(&ps, 3, 40 + 15 * i);
        pb_wr_t m = pb_wr(dm, sizeof dm);
        pb_put_varint(&m, 1, (uint32_t)n->batt);
        float v = 3.6f + 0.1f * i, cu = 4.5f + i;
        uint32_t vb, cb;
        memcpy(&vb, &v, 4); memcpy(&cb, &cu, 4);
        pb_put_fix32(&m, 2, vb);
        pb_put_fix32(&m, 3, cb);
        pb_wr_t x = pb_wr(ni, sizeof ni);
        pb_put_varint(&x, 1, n->num);
        pb_put_bytes(&x, 2, c, u.n);
        pb_put_bytes(&x, 3, pos, ps.n);
        if (i) { float snr = 7.0f - 3 * i; uint32_t sb; memcpy(&sb, &snr, 4); pb_put_fix32(&x, 4, sb); }
        pb_put_fix32(&x, 5, plat_unix_time() - 60 * (uint32_t)(i * i * 7));
        pb_put_bytes(&x, 6, dm, m.n);
        if (i) pb_put_varint(&x, 9, (uint32_t)(i - 1));
        w = pb_wr(a, sizeof a);
        pb_put_bytes(&w, 4, ni, x.n);
        push(a, w.n);
    }
    static const char *const CH[] = { "", "Workshop" };
    for (int i = 0; i < 8; i++) {
        uint8_t st[40], ch[60];
        pb_wr_t sw = pb_wr(st, sizeof st);
        pb_put_bytes(&sw, 2, "\x01", 1);
        if (i < 2 && CH[i][0]) pb_put_bytes(&sw, 3, CH[i], strlen(CH[i]));
        pb_wr_t cw = pb_wr(ch, sizeof ch);
        if (i) pb_put_varint(&cw, 1, (uint32_t)i);
        pb_put_bytes(&cw, 2, st, sw.n);
        pb_put_varint(&cw, 3, i == 0 ? 1 : i == 1 ? 2 : 0);
        w = pb_wr(a, sizeof a);
        pb_put_bytes(&w, 10, ch, cw.n);
        push(a, w.n);
    }
    w = pb_wr(a, sizeof a);
    pb_put_varint(&w, 7, id);
    push(a, w.n);
    s_next_chat = sim_ms() + 4000;
}
static void on_toradio(const uint8_t *b, size_t n)
{
    pb_rd_t r = pb_rd(b, n);
    uint32_t f; int wt;
    while (pb_next(&r, &f, &wt)) {
        if (f == 3 && wt == PB_VARINT) send_config((uint32_t)pb_varint(&r));
        else if (f == 1 && wt == PB_LEN) {                       /* a packet to send: ack it, reply later */
            pb_rd_t p = pb_sub(&r, NULL, NULL);
            uint32_t g, id = 0; int pw;
            while (pb_next(&p, &g, &pw)) { if (g == 6 && pw == PB_FIX32) id = pb_fix32(&p); else pb_skip(&p, pw); }
            uint8_t routing[4];
            pb_wr_t rw = pb_wr(routing, sizeof routing);
            pb_put_varint(&rw, 3, 0);                              /* error_reason NONE: delivered */
            fromradio_packet(ME, ME, 5, routing, rw.n, id, id + 1);
            s_reply_at = sim_ms() + 2500;
            s_reply_to_id = id;
        }
        else pb_skip(&r, wt);
    }
}
static void step(void)
{
    uint32_t now = sim_ms();
    static const char *const CHAT[] = { "Morning all, relay battery is at 87%.", "Anyone near the river? Kayak club is out until noon.",
                                        "Garden sensor reads 18.5 C.", "Testing from the hilltop, hear me?" };
    if (s_reply_at && now >= s_reply_at) {
        s_reply_at = 0;
        const char *t = "Got it, thanks!";
        fromradio_packet(NODES[1].num, MESH_BROADCAST, 1, (const uint8_t *)t, strlen(t), 0, 0x1000 + s_reply_to_id);
    }
    if (s_next_chat && now >= s_next_chat) {
        const char *t = CHAT[s_chat % 4];
        const fake_node_t *n = &NODES[1 + s_chat % 3];
        fromradio_packet(n->num, MESH_BROADCAST, 1, (const uint8_t *)t, strlen(t), 0, 0x2000 + (uint32_t)s_chat);
        s_chat++;
        s_next_chat = s_chat < 4 ? now + 6000 : 0;
    }
}

bool plat_usbser_present(void) { return s_plugged; }
bool plat_usbser_open(int baud) { (void)baud; if (!s_plugged) return false; s_open = true; s_qh = s_qt = 0; return true; }
void plat_usbser_close(void) { s_open = false; }
int plat_usbser_write(const void *buf, size_t n)
{
    const uint8_t *b = buf;
    for (size_t i = 0; i < n; i++) { int len = mesh_framer_feed(&s_fr, b[i]); if (len > 0) on_toradio(s_fr.buf, (size_t)len); }
    return (int)n;
}
int plat_usbser_read(void *buf, size_t n, int timeout_ms)
{
    if (!s_open || !s_plugged) return -1;
    for (int waited = 0;; waited += 10) {
        step();
        pthread_mutex_lock(&s_mx);
        size_t k = 0;
        uint8_t *o = buf;
        while (k < n && s_qh != s_qt) { o[k++] = s_q[s_qh]; s_qh = (s_qh + 1) % sizeof s_q; }
        pthread_mutex_unlock(&s_mx);
        if (k || waited >= timeout_ms) return (int)k;
        usleep(10000 / 15 + 1);                         /* sim time runs about 15x real time */
    }
}
