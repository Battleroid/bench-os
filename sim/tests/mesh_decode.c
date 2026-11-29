/* Decode a meshcap capture (lines "FRAME <len> <hex>") with Bench OS's own Meshtastic codec and
 * print what it understood, so the field numbers can be checked against a real node. Also checks
 * the framer and the encoder round trip. Build: see sim/tests/run_mesh_decode.sh. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "t5desk/mesh.h"
#include "t5desk/pb.h"

/* the plat calls mesh.c uses, stubbed */
uint32_t plat_unix_time(void) { return 1764400000; }
uint32_t plat_ms(void) { return 0; }
void *plat_realloc(void *p, size_t n) { return n ? realloc(p, n) : (free(p), NULL); }
int plat_usbser_write(const void *b, size_t n) { (void)b; return (int)n; }
int plat_usbser_read(void *b, size_t n, int t) { (void)b; (void)n; (void)t; return -1; }
bool plat_usbser_present(void) { return false; }
bool plat_usbser_open(int b) { (void)b; return false; }
void plat_usbser_close(void) {}
typedef struct plat_sem plat_sem_t;
plat_sem_t *plat_sem_new(void) { return NULL; }
void plat_sem_give(plat_sem_t *s) { (void)s; }
bool plat_sem_take(plat_sem_t *s, int t) { (void)s; (void)t; return true; }
void plat_sleep_ms(int ms) { (void)ms; }
bool plat_thread(void (*fn)(void *), void *a, int k, const char *n) { (void)fn; (void)a; (void)k; (void)n; return true; }

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main(int argc, char **argv)
{
    /* encoder -> framer round trip */
    uint8_t pl[64], fr[80];
    pb_wr_t w = pb_wr(pl, sizeof pl);
    pb_put_varint(&w, 3, 0x42454e43);
    pb_put_fix32(&w, 6, 0xdeadbeef);
    pb_put_bytes(&w, 2, "hi", 2);
    size_t k = mesh_frame(fr, sizeof fr, pl, w.n);
    mesh_framer_t f = { 0 };
    int got = -1;
    mesh_framer_feed(&f, 'x');                                   /* debug text before a frame */
    for (size_t i = 0; i < k; i++) { int r = mesh_framer_feed(&f, fr[i]); if (r > 0) got = r; }
    CHECK(got == (int)w.n && !memcmp(f.buf, pl, w.n));
    pb_rd_t r = pb_rd(f.buf, (size_t)got);
    uint32_t fld; int wt;
    CHECK(pb_next(&r, &fld, &wt) && fld == 3 && wt == PB_VARINT && pb_varint(&r) == 0x42454e43);
    CHECK(pb_next(&r, &fld, &wt) && fld == 6 && wt == PB_FIX32 && pb_fix32(&r) == 0xdeadbeef);
    char s[8];
    CHECK(pb_next(&r, &fld, &wt) && fld == 2 && wt == PB_LEN && (pb_str(&r, s, sizeof s), !strcmp(s, "hi")));
    CHECK(!pb_next(&r, &fld, &wt) && !r.err);
    uint8_t bad[] = { 0x0a, 0x05, 0x01 };                        /* a length past the end */
    r = pb_rd(bad, sizeof bad);
    CHECK(pb_next(&r, &fld, &wt));
    pb_sub(&r, NULL, NULL);
    CHECK(r.err);

    if (argc < 2) { printf("%s\n", fails ? "FAILED" : "codec ok (no capture given)"); return fails != 0; }
    FILE *in = fopen(argv[1], "r");
    if (!in) { perror(argv[1]); return 2; }
    uint32_t cfg = argc > 2 ? (uint32_t)strtoul(argv[2], NULL, 0) : 0x42454e43;
    char line[4096];
    int frames = 0;
    while (fgets(line, sizeof line, in)) {
        int n;
        char hex[2100];
        if (sscanf(line, "FRAME %d %2099s", &n, hex) != 2 || n <= 0 || n > 512) continue;
        uint8_t b[512];
        for (int i = 0; i < n; i++) sscanf(hex + 2 * i, "%2hhx", &b[i]);
        mesh_test_feed(b, (size_t)n, cfg);
        frames++;
    }
    fclose(in);
    const mesh_t *m = mesh_get();
    printf("frames %d  decoded %u  bad %u  state %s  my_num set %s  firmware '%s'\n", frames, m->rx_frames, m->bad_frames,
           m->state == MESH_READY ? "READY (config_complete_id matched)" : "not ready", m->my_num ? "yes" : "no", m->firmware);
    printf("channels %d:", m->nchannels);
    for (int i = 0; i < m->nchannels; i++) printf(" [%d role %d '%s']", m->channels[i].index, m->channels[i].role, mesh_channel_name(m, m->channels[i].index));
    printf("\nnodes %d\n", m->nnodes);
    for (int i = 0; i < m->nnodes; i++) {
        const mesh_node_t *n = &m->nodes[i];
        /* names and the position stay private: show only that they decoded */
        printf("  node%s: id %s, long name %zu chars, short name %zu chars, hw %d, position %s, metrics %s (util %.1f%%)\n",
               n->num == m->my_num ? " (this node)" : "", n->num == m->my_num ? "(mine)" : n->id, strlen(n->long_name), strlen(n->short_name),
               n->hw_model, n->has_pos ? "yes" : "no", n->has_dev ? "yes" : "no", n->chan_util);
    }
    printf("messages %d\n", m->nmsgs);
    CHECK(m->bad_frames == 0);
    printf("%s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
